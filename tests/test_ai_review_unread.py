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
from build_config import requires
from test_ai_host_review_turn import in_his_file, shown
from test_ai_review_kept import OLD, Ws
from wpe_driver import (ALT, ASKS_ROW, REVIEW_ROW, go_to_messages, go_to_the_pane, wait_screen, wait_trace,
                        wait_until)

ESC = "\x1b"
pytestmark = pytest.mark.wpe_row_budget(240)

STAYS = "changeset review stays"
LIMIT_S = 4                        # AIToolTimeout: a git that hangs is ended after it
ESC_LIMIT_S = 120                  # and where he ends the wait himself: never before his key
WRITES = "TOOL write_file old.txt\nthe run's\n@@END@@TURN@@DONE ok"
PGDN = "\x1b[6~"
SECOND = "his second\n"
TWO_RUNS = WRITES + "@@TURN@@TOOL write_file second.txt\nthe second run's\n@@END@@TURN@@DONE ok@@TURN@@DONE ok"


def _workspace(tmp_path, copy, reply=WRITES, limit=LIMIT_S):
    held = KthGit(tmp_path)
    more = gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", limit)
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
    ws, held = _workspace(tmp_path, copy, limit=LIMIT_S if how == "hangs" else ESC_LIMIT_S)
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
        assert wait_until(s, lambda: REVIEW_ROW in shown(s).splitlines()[-1], 20, what="the bottom row"), shown(s)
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
        assert REVIEW_ROW in shown(s).splitlines()[-1], shown(s)
        assert ws.trace().count(gui_owner.REVIEW_SETTLED) == 1, "it opened again by itself"


# @scenario SC-ai-review-unread-07
@pytest.mark.parametrize("window", ["file", "pane", "Messages"])
@pytest.mark.parametrize("kind", ["builtin", pytest.param("hosted", marks=requires("enable-ai-agent-host"))])
def test_the_review_of_a_run_never_opens_by_itself(tmp_path, kind, window):
    """He pressed nothing since he sent the task, in his file, in the pane or in Messages.  The run ends: the bottom
    row names the key at once, a, r and Enter are the window's and answer nothing, and Alt-A O opens it."""
    ws = Ws(tmp_path, builtin=WRITES) if kind == "builtin" else Ws(tmp_path, "exits")
    with ws.start() as s:
        if window == "Messages":
            go_to_messages(s)
        elif window == "pane":
            go_to_the_pane(s)
        ws.ask()
        assert wait_until(s, lambda: REVIEW_ROW in shown(s).splitlines()[-1], 60, what="the bottom row"), shown(s)
        after = (ws.dir / "old.txt").read_text()
        s._drain(2.0)
        for key in ("a", "r", "\r"):
            s.key(key, delay=0.4)
        assert ws.trace().count(gui_owner.REVIEW_SETTLED) == 0, "it opened by itself:\n" + ws.trace()[-1200:]
        assert (ws.dir / "old.txt").read_text() == after
        s.key(ESC, delay=0.5)
        ws.open_it()
        ws.answer("r")
        ws.is_put_back()


# @scenario SC-ai-review-unread-06
def test_a_review_left_for_later_waits_for_his_key_in_every_window(tmp_path):
    """Esc leaves it.  He goes to the assistant's pane, to his file and to Messages: it opens in none of them, his
    keys are the window's, and the bottom row names the key that opens it."""
    ws = Ws(tmp_path, builtin=WRITES)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        s.key(ESC, delay=1.0)
        assert "changeset review left" in ws.trace(), ws.trace()[-800:]
        for window in ("\x1b2", "\x1b1", "\x1b3"):
            s.key(window, delay=0.8)
            s.key(PGDN, delay=1.2)
            assert REVIEW_ROW in shown(s).splitlines()[-1], shown(s)
        assert ws.trace().count(gui_owner.REVIEW_SETTLED) == 1, "it opened by itself:\n" + ws.trace()[-1200:]
        s.open_question_by_key()
        ws.opens(count=2)
        ws.answer("r")
        ws.is_put_back()


# @scenario SC-ai-review-unread-02
@pytest.mark.parametrize("leaves", ["he-leaves", "he-stays", "he-reverts"])
def test_a_git_that_hangs_does_not_keep_him_from_a_new_task(tmp_path, leaves):
    """He asks for a task while a review is owed and git hangs: one sentence, and the task starts.  The review
    is not lost, nor is it mixed with the new run's: the older one is offered once the newer is answered, in
    the same session or at the next starts, and r in each puts back its own run's file alone.  After a revert
    he can still take back, the older one waits for the end of his next task, and Messages says so."""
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
        if leaves == "he-stays":
            _keep_the_newer_and_revert_the_older(ws, second)
            return
        if leaves == "he-reverts":
            _open_review(ws)
            ws.answer("r")
            assert wait_until(s, lambda: second.read_text() == SECOND, 40, what="his second file"), ws.trace()[-1500:]
            assert (ws.dir / "old.txt").read_text() == "the run's\n", "r put back a file of the other run"
            assert "an older review comes after that" in shown(s), shown(s)
            _open_review(ws)                  # the way back is still there, and the older review did not take its place
            ws.answer("r")
            assert wait_until(s, lambda: second.read_text() != SECOND, 40, what="the way back"), ws.trace()[-1500:]
            s._drain(2.0)
            assert "review left files=" not in ws.trace(), "the older review came before his next task:\n" + shown(s)
            in_his_file(s)
            ws.ask()                          # it only reads: its end brings the older review all the same
            assert wait_until(s, lambda: "review left files=" in ws.trace(), 60, what="the older review"), ws.trace()[-1500:]
            _open_review(ws)
            ws.answer("r")
            ws.is_put_back()
            assert second.read_text() != SECOND, "r put back a file of the other run"
            return
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(20) is not None
    with _next_start(ws, held):
        _keep_the_newer_and_revert_the_older(ws, second)


def _open_review(ws):
    reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
    ws.s.open_question_by_key()
    ws.opens(count=reviews + 1)


def _keep_the_newer_and_revert_the_older(ws, second):
    """The newer review is answered with a; then the older one is offered, and r in it puts back its own file."""
    s, seconds = ws.s, second.read_text()
    _open_review(ws)
    ws.answer("a")
    assert wait_screen(s, "for your review", 30), "the older review is not offered:\n" + shown(s) + ws.trace()[-1200:]
    _open_review(ws)
    ws.answer("r")
    ws.is_put_back()
    assert second.read_text() == seconds, "r put back a file of the other run"


# @scenario SC-ai-review-unread-05
@pytest.mark.parametrize("ends", ["left", "killed"])
def test_older_reviews_of_an_editor_that_is_gone_come_one_by_one(tmp_path, ends):
    """Three runs, two reviews left for later and one unanswered, and the editor ends.  At the next start he
    reverts the newest and gives a task that writes nothing: the revert is final then, and the next review comes."""
    turns = "@@TURN@@".join("TOOL write_file f%d.txt\nrun %d\n@@END@@TURN@@DONE ok" % (i, i) for i in (1, 2, 3))
    ws = Ws(tmp_path, builtin=turns)
    names = [ws.dir / ("f%d.txt" % i) for i in (1, 2, 3)]
    for name in names:
        name.write_text("his\n")              # git does not track them: the old texts are the editor's copies
    with ws.start() as s:
        for i in (1, 2, 3):
            in_his_file(s)
            ws.ask("task %d" % i)
            assert wait_until(s, lambda: ws.trace().count("agent done") >= i
                              and "question waits for the user" in ws.trace().rpartition("agent done")[2], 90,
                              what="review %d" % i), ws.trace()[-1500:]
            if i < 3:
                _open_review(ws)
                s.key(ESC, delay=1.0)
        if ends == "left":
            in_his_file(s)
            s.key("\033x", delay=0.0)
            assert s.ended_within(60) == 0, shown(s)
        else:
            s.kill_editor(signal.SIGKILL)
            assert s.ended_within(20) is not None
    ws.env["XWPE_AI_MOCK_REPLY"] = "@@TURN@@".join(["DONE ok"] * 3)
    with ws.start() as s:
        assert wait_screen(s, "for your review", 20), shown(s)
        for i in (3, 2, 1):
            _open_review(ws)
            ws.answer("r")
            assert wait_until(s, lambda: names[i - 1].read_text() == "his\n", 40, what="his file %d" % i), ws.trace()[-1200:]
            assert [n.read_text() for n in names[:i - 1]] == ["run %d\n" % k for k in range(1, i)], "r put back another run's file"
            assert ("an older review comes after that" in shown(s).rsplit("Alt-A O, then r", 1)[1]) == (i > 1), shown(s)
            offers = ws.trace().count("review left files=")
            in_his_file(s)
            ws.ask("only reads")
            if i > 1:
                assert wait_until(s, lambda: ws.trace().count("review left files=") > offers, 60, what="the next older review"), \
                    ws.trace()[-1200:]
        assert wait_trace(s, ws.ai, "changeset way back over", 60, count=3), ws.trace()[-800:]
        assert "Alt-A O" not in shown(s).splitlines()[-1], "something still waits:\n" + shown(s)


# @scenario SC-ai-review-unread-03
def test_a_review_with_nothing_changed_still_ends_in_silence(tmp_path):
    """Every place was seen and nothing changed: no question, no line on the bottom row."""
    ws, _held = _workspace(tmp_path, "private-copy", reply="TOOL run_command true@@TURN@@DONE ok")
    with ws.start() as s:
        ws.ask()
        assert wait_trace(s, ws.ai, "agent done", 60), ws.trace()[-1500:]
        s._drain(2.0)
        assert not [w for w in (ASKS_ROW, REVIEW_ROW) if w in shown(s)] and STAYS not in ws.trace(), shown(s)
