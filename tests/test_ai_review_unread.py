"""A review that git did not let the editor read whole is not over.

The user opens the review of a run and git is stopped with Esc, or hangs until
the tool limit ends it.  Its silence says nothing about his files: the review
stays owed and on disk, the bottom row says which key reads it again, and r
puts his files back, now and at the next start.  A git that hangs never keeps
him from a new task either.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_review_unread.py
"""
import signal

import pytest

import git_questions
import gui_owner
from git_standin import KthGit
from test_ai_host_review_turn import in_his_file, shown
from test_ai_review_kept import OLD, Ws
from wpe_driver import ALT, wait_screen, wait_trace, wait_until

ESC = "\x1b"
pytestmark = pytest.mark.wpe_row_budget(240)

STAYS = "changeset review stays"
ASKS = "The assistant asks: "
LIMIT_S = 4                        # AIToolTimeout: a git that hangs is ended after it
WRITES = "TOOL write_file old.txt\nthe run's\n@@END@@TURN@@DONE ok"
SECOND = "his second\n"
TWO_RUNS = WRITES + "@@TURN@@TOOL write_file second.txt\nthe second run's\n@@END@@TURN@@DONE ok"


def _workspace(tmp_path, copy, reply=WRITES):
    held = KthGit(tmp_path)
    more = gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", LIMIT_S)
    if copy == "no-private-copy":
        more["XWPE_AI_CONTAIN_FORCE"] = "no-bwrap"
    return Ws(tmp_path, builtin=reply, standin=held, **more), held


def _owed_in_his_file(ws, s):
    ws.ask()
    ws.owed()
    in_his_file(s)


def _next_start(ws, held):
    """A new start that offers the review, with a trace of its own."""
    held.trace_path.unlink()
    s = ws.start()
    assert wait_screen(s, "for your review", 20), "the next start does not offer the review:\n" + shown(s)
    return s


# @scenario SC-ai-review-unread-01
@pytest.mark.parametrize("copy", ["private-copy", "no-private-copy"])
@pytest.mark.parametrize("how", ["esc", "esc-in-the-second-reading", "hangs"])
@pytest.mark.parametrize("k", [1, 4])
def test_a_review_git_gave_no_answer_for_stays_his(tmp_path, copy, how, k):
    """He stops the reading, or git hangs, at the first question or a later one: the bottom row offers the
    review again and the pane says why.  In the session Alt-A O and r put his file back; after a kill the
    next start offers it and r does the same."""
    ws, held = _workspace(tmp_path, copy)
    with ws.start() as s:
        _owed_in_his_file(ws, s)
        if how == "esc-in-the-second-reading":
            ws.open_it()
            s.key("c", delay=0.5)
            assert wait_screen(s, "Commit message", 30), shown(s)
            held.arm(held.starts_so_far() + k)
            s.key(ESC, delay=0.3)
        else:
            held.arm(held.starts_so_far() + k, later=how == "hangs")
            s.open_question_by_key()
        assert wait_until(s, held.held_pids, 40, what="git to hang"), shown(s)
        if how != "hangs":
            assert wait_screen(s, "reading the changes", 20), shown(s)
            s.key(ESC, delay=0.3)
        assert wait_trace(s, held.trace_path, STAYS, 90), ws.trace()[-1500:]
        held.release()
        assert wait_until(s, lambda: ASKS in shown(s).splitlines()[-1], 20, what="the bottom row"), shown(s)
        assert "this review is not over" in shown(s), shown(s)
        assert (ws.dir / "old.txt").read_text() == "the run's\n", "something was put back unasked"
        if k == 1:
            reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
            s.open_question_by_key()
            ws.opens(count=reviews + 1)
            ws.answer("r")
            ws.is_put_back()
            return
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(20) is not None
    with _next_start(ws, held):
        ws.open_it()
        ws.answer("r")
        ws.is_put_back()


# @scenario SC-ai-review-unread-04
@pytest.mark.parametrize("key", ["a", "r"])
def test_the_bottom_row_goes_on_naming_the_key_of_a_review_that_stays(tmp_path, key):
    """Git does not answer for a file, he answers what he sees, and the review stays: the pane says that the bottom
    row names the key, and it does, also when the run's own last line is over."""
    ws = Ws(tmp_path, builtin=WRITES, **git_questions.unanswered("diff"))
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        ws.answer(key)
        assert wait_trace(s, ws.ai, STAYS, 40), ws.trace()[-1200:]
        s._drain(6.0)                          # the line "The assistant has finished" stands for a few seconds
        assert ASKS in shown(s).splitlines()[-1], shown(s)


# @scenario SC-ai-review-unread-02
def test_a_git_that_hangs_does_not_keep_him_from_a_new_task(tmp_path):
    """He asks for a task while a review is owed and git hangs: one sentence, and the task starts.  The review
    is not lost, nor is it mixed with the new run's: the next starts offer both, and r in each puts back
    its own run's file alone."""
    ws, held = _workspace(tmp_path, "private-copy", reply=TWO_RUNS)
    second = ws.dir / "second.txt"
    second.write_text(SECOND)                 # git does not track it: its old text is a copy of the editor's
    with ws.start() as s:
        _owed_in_his_file(ws, s)
        held.arm(held.starts_so_far() + 1, later=True)
        s.open_question_by_key()
        assert wait_trace(s, held.trace_path, STAYS, 90), ws.trace()[-1500:]
        s.key(ALT.AI, delay=0.5)
        s.key("g", delay=0.6)
        s.key("another task", delay=0.2)
        s.key("\r", delay=0.5)
        assert wait_trace(s, held.trace_path, "changeset put aside kept=1", 90), ws.trace()[-1500:]
        held.release()
        assert wait_trace(s, held.trace_path, "agent task=another task", 20), "the task did not start:\n" + shown(s)
        assert wait_until(s, lambda: second.read_text() != SECOND, 60, what="the second run's write"), ws.trace()[-1500:]
        assert wait_until(s, lambda: ws.trace().count("changeset kept files=1 pending=0") >= 2, 60, what="its review"), \
            ws.trace()[-1500:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(20) is not None
    with _next_start(ws, held) as s:          # the newest first
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: second.read_text() == SECOND, 40, what="his second file"), ws.trace()[-1500:]
        assert (ws.dir / "old.txt").read_text() == "the run's\n", "r put back a file of the other run"
    with _next_start(ws, held):
        ws.open_it()
        ws.answer("r")
        ws.is_put_back()
        assert second.read_text() == SECOND


# @scenario SC-ai-review-unread-03
def test_a_review_with_nothing_changed_still_ends_in_silence(tmp_path):
    """Every place was seen and nothing changed: no question, no line on the bottom row."""
    ws, _held = _workspace(tmp_path, "private-copy", reply="TOOL run_command true@@TURN@@DONE ok")
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "agent done", 60), ws.trace()[-1500:]
        s._drain(2.0)
        assert ASKS not in shown(s) and STAYS not in ws.trace(), shown(s)
