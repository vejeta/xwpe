"""He quits while the assistant is at work: the editor asks before it cuts the task off.

The built-in assistant's request, a command it runs, Build & fix and a hosted engine in its turn all end with
the editor.  Each is asked about, with git and without, whether a file of the run already waits for his review
or not, and Enter is Cancel: the task goes on.  What the run changed so far is there at the next start.
"""
import os
import signal

import pytest

import git_questions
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
    """The command ends while the box is up, and the assistant's last reply waits for the box to close.  He has
    said that he leaves: its changes are saved, he is asked nothing more, and the next start has the review.
    The command's own result says nothing of the quit's look at the files."""
    ws, begin = _at_work(tmp_path, "command after a write", git)
    with ws.start() as s:
        begin(s)
        assert AT_WORK in _quit_question(ws, s), shown(s)
        (ws.dir / "go").write_text("go on\n")
        assert wait_until(s, lambda: "agent reply held" in ws.trace(), 60, what="the last reply"), ws.trace()[-800:]
        assert "not started" not in ws.trace(), "the quit wrote into the command's result"
        s.key(QUIT, delay=0.0)
        assert s.ended_within(END_S) == 0, shown(s)
    assert _asked(ws) == 1, "he was asked again about work that is saved"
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


# @scenario SC-ai-quit-at-work-16
@HOSTED
@pytest.mark.parametrize("when", ["as-it-begins", "in-its-turn"])
def test_the_pane_says_that_the_session_ended_with_its_window(tmp_path, when):
    """He closes the window the hosted session was started from and lets the work go: the pane's last word is no
    longer that the agent is working."""
    if when == "as-it-begins":
        ws, held = _checkpoint_held(tmp_path, "hosted")
    else:
        ws, held = Ws(tmp_path, "busy"), None
    with ws.start() as s:
        ws.ask()
        if held:
            assert wait_screen(s, CHECKPOINT, 30), shown(s)
        else:
            assert wait_trace(s, ws.ai, "host send", 30), ws.trace()[-800:]
            in_his_file(s)
        s.key(CTRL_W, delay=0.5)
        if held:
            held.release()
        assert wait_screen(s, ENDS_WITH_WINDOW, 20), shown(s)
        assert wait_until(s, lambda: gui_owner.QUESTION_READS_KEYS in
                          gui_owner.trace_text(ws.ui).rpartition("ask Close the window?")[2], 20, what="the box to read keys")
        s.key("e", delay=0.5)
        assert wait_screen(s, "its window was closed", 20), shown(s)
        assert "working..." not in shown(s).rsplit("its window was closed", 1)[1], shown(s)


# @scenario SC-ai-quit-at-work-15
def test_closing_the_window_of_a_run_that_is_done_asks_nothing(tmp_path):
    """The assistant said its last word and its review waits: Ctrl-W ends no work, so nothing says it does.  The
    window goes, the review goes on waiting, and r puts his file back."""
    ws = Ws(tmp_path, builtin=WRITES + "DONE ok")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        in_his_file(s)
        s.key(CTRL_W, delay=1.0)
        assert ENDS_WITH_WINDOW not in shown(s), shown(s)
        assert wait_until(s, lambda: "target gone" in ws.trace(), 20, what="the window to go"), shown(s)
        ws.open_it()
        ws.answer("r")
        ws.is_put_back()


# @scenario SC-ai-quit-at-work-11
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_a_run_that_only_waits_for_its_review_is_not_at_work(tmp_path, git):
    """The assistant said its last word and its review waits while he is in his file: he leaves without a question."""
    ws = Ws(tmp_path, git=git, builtin=WRITES + "DONE ok")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        in_his_file(s)
        s.key(ALT_X, delay=0.0)
        assert s.ended_within(END_S) == 0, shown(s)
    assert _asked(ws) == 0, "he was asked about work that is safe"
    with ws.start() as s:
        assert wait_screen(s, "1 file waits for your review", 20), shown(s)


# It writes once the row says so: after the review of the run was looked at and kept.
# Then it holds at a pipe that nobody writes to.
JOB = "(read x < go; echo late > job.txt; read x < hold) > /dev/null 2>&1 &"


# @scenario SC-ai-quit-at-work-12
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
def test_a_program_the_run_left_running_is_at_work_until_he_lets_it_go(tmp_path, git):
    """With no sandbox a program that a command put in the background lives until the editor ends.  The run is done
    and only its review waits: the quit asks all the same, once, and what the program wrote until it was ended is in
    the review of the next start.  It wrote after its command had ended, as a server he started himself would while he
    edits, so r leaves the file and names it, and takes back the rest."""
    ws = Ws(tmp_path, git=git, builtin=WRITES + "TOOL run_command " + JOB + "@@TURN@@DONE ok",
            XWPE_AI_CONTAIN_FORCE="none")
    os.mkfifo(ws.dir / "go")
    os.mkfifo(ws.dir / "hold")
    late = ws.dir / "job.txt"
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_trace(s, ws.ui, "with-editor -> kept", 30), "the program did not outlive its command"
        assert wait_trace(s, ws.ai, "changeset kept files=", 60)
        in_his_file(s)
        (ws.dir / "go").write_text("x\n")
        assert wait_until(s, lambda: late.exists() and late.read_text() == "late\n", 30, what="what the program wrote")
        assert "A program the assistant started still runs" in _quit_question(ws, s), shown(s)
        s.key(QUIT, delay=0.0)
        assert s.ended_within(60) == 0, shown(s)
    assert _asked(ws) == 1, "he was asked twice for one thing"
    with ws.start() as s:
        ws.open_it()
        assert "job.txt" in shown(s), "what the program wrote last is in no review:\n" + shown(s)
        assert "by it or by you" in shown(s), shown(s)
        ws.answer("r")
        assert wait_screen(s, "reverted;", 40), shown(s)
        assert late.read_text() == "late\n", "a file that may be his was taken back:\n" + shown(s)
        assert (ws.dir / "old.txt").read_text() == OLD, shown(s)


# @scenario SC-ai-quit-at-work-13
@pytest.mark.parametrize("review", ["nothing-changed", "answered"])
def test_a_program_left_running_is_asked_about_with_no_review_beside_it(tmp_path, review):
    """The run is over and no review waits: it changed nothing, or he has answered.  Its program still runs, so the
    quit names it and Enter is Cancel, and says nothing of changes; the program ends with the editor."""
    writes = WRITES if review == "answered" else ""
    ws = Ws(tmp_path, builtin=writes + "TOOL run_command sh -c 'echo $$ > ../job.pid; read x < ../hold' > /dev/null 2>&1 &"
                              "@@TURN@@DONE ok", XWPE_AI_CONTAIN_FORCE="none")
    os.mkfifo(tmp_path / "hold")                  # beside his folder: in it nothing is changed
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ui, "with-editor -> kept", 30), "the program did not outlive its command"
        if review == "answered":
            ws.owed()
            ws.open_it()
            s.key("a", delay=1.0)
        else:
            assert wait_trace(s, ws.ai, "agent end reason=done", 30), ws.trace()[-800:]
        pid = tmp_path / "job.pid"
        assert wait_until(s, lambda: pid.exists() and pid.read_text().strip(), 20, what="the program's number")
        job = int(pid.read_text())
        assert gui_owner.process_running(job), "the program is over already"
        in_his_file(s)
        box = " ".join(_quit_question(ws, s).split())
        assert "A program the assistant started still runs" in box and "Its changes" not in box, shown(s)
        s.key("\r", delay=0.8)
        assert s.proc.poll() is None and gui_owner.process_running(job), "Enter ended it"
        _quit_question(ws, s)
        s.key(QUIT, delay=0.0)
        assert s.ended_within(END_S) == 0
    assert not gui_owner.process_running(job), "the program outlived the editor"


# @scenario SC-ai-quit-at-work-14
@pytest.mark.parametrize("ends", ["left", "killed"])
def test_the_last_reply_is_kept_beside_the_review(tmp_path, ends):
    """The assistant's last word is on the screen and its review waits.  He quits, or the editor is killed: the next
    start has the review, and the conversation has the reply."""
    ws = Ws(tmp_path, builtin=WRITES + "DONE The moat is filled.")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        in_his_file(s)
        if ends == "left":
            s.key(ALT_X, delay=0.0)
            assert s.ended_within(END_S) == 0, shown(s)
        else:
            assert wait_trace(s, ws.ai, "changeset kept files=", 60), ws.trace()[-800:]
            s.kill_editor(signal.SIGKILL)
            assert s.ended_within(20) is not None
    talk = "".join(p.read_text() for p in (tmp_path / "state").rglob("*.session"))
    assert talk.count("The moat is filled.") == 1, "the reply is lost, or there twice:\n" + talk
    with ws.start() as s:
        assert wait_screen(s, "for your review", 20), shown(s)


# @scenario SC-ai-quit-at-work-10
@pytest.mark.parametrize("then", ["he-stays", "he-leaves", "a-second-alt-x"])
@pytest.mark.parametrize("why", ["no-copy", "no-folder"])
def test_a_change_that_cannot_be_saved_is_named_before_the_editor_is_gone(tmp_path, why, then):
    """He lets the task go, and then an old text cannot be copied: git gives none, or the folder takes no file.
    He is asked once more with the file's name, and Enter is Cancel: the editor stays, with the review and r."""
    more = git_questions.unanswered("kept-texts") if why == "no-copy" else {}
    ws = Ws(tmp_path, builtin=WRITES + "TOOL run_command " + HOLDS + "@@TURN@@DONE ok", **more)
    os.mkfifo(ws.dir / "go")
    folder = tmp_path / "state" / "xwpe" / "checkpoints"
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, (ws.dir / "began").exists, 60, what="the command to run"), shown(s)
        shut = [folder, *folder.iterdir()] if why == "no-folder" else []      # the run's own folder is in it
        for place in shut:
            place.chmod(0o500)
        try:
            box = " ".join(_quit_question(ws, s).split())
            assert AT_WORK in box and "are kept" not in box and "is kept" not in box, shown(s)
            before = _asked(ws)
            s.key(QUIT, delay=0.0)
            assert wait_until(s, lambda: _asked(ws) > before, OWED_S, what="the question about the file"), \
                "the editor ended and did not say what is lost"
            asked = " ".join(ws.quit_question().split())
            assert "cannot be kept for the next start" in asked and AT_WORK not in asked, asked
            if why == "no-copy":
                assert "old.txt cannot" in asked, asked
            if then == "he-stays":
                s.key("\r", delay=1.0)
                assert s.proc.poll() is None and "cannot be kept" not in shown(s), shown(s)
                assert wait_until(s, lambda: "Alt-A O" in shown(s).splitlines()[-1], 30, what="the review's key"), shown(s)
                ws.open_it()
                assert "old.txt" in shown(s), shown(s)
                return
            s.key(QUIT if then == "he-leaves" else ALT_X, delay=0.5)
            if then == "a-second-alt-x":      # it answers no question it did not see
                assert s.proc.poll() is None and "cannot be kept" in shown(s), shown(s)
                s.key(QUIT, delay=0.0)
            assert s.ended_within(END_S) == 0, shown(s)
            assert _asked(ws) == before + 1, "he was asked a third time"
        finally:
            for place in shut:
                place.chmod(0o700)


# @scenario SC-ai-quit-at-work-04
@requires("enable-ai-agent-host")
def test_a_hosted_session_between_two_turns_is_not_at_work(tmp_path):
    """The engine waits for his next words: nothing is cut off and its review is kept, so the quit asks nothing."""
    ws = Ws(tmp_path, "ends-turns")
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "host result", 60), ws.trace()[-1500:]
        s.key(ALT_X, delay=0.0)
        assert s.ended_within(END_S) == 0, shown(s)
    assert _asked(ws) == 0, "he was asked about work that is safe"
    with ws.start() as s:
        assert wait_screen(s, AT_THE_START, 20), shown(s)
