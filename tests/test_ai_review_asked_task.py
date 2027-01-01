"""He asks for a task or the chat while the review of an earlier run is not answered.

He asked for a prompt and not for the review, so nothing he types keeps or
reverts a file, from the first letter on: r would revert everything, a would
keep it and f would go file by file.  The review takes a plain letter only
when he opened it himself (Alt-A O, a click), Alt-A and any other letter does
what that key does everywhere, and his words are in the task box.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_review_asked_task.py
"""
import re
import signal

import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import in_his_file, shown
from test_ai_review_kept import OLD, UNASKED, Ws
from wpe_driver import ALT, pane_rows_drawn, pane_says, wait_screen, wait_trace, wait_until

ESC = "\x1b"
REVIEW_WAITS = "review question waits for the user"
PROMPT = "Prompt ("
WRITES = "TOOL write_file old.txt\nthe run's\n@@END@@TURN@@DONE ok"
WORDS = ["refactor the parser", "a test for it", "fix it"]      # r reverts, a keeps, f goes file by file
PAUSES = [0.3, 1.5, 3.0]                                        # beside the second of silence, before it and after it
REVIEW_LINE = "agent " + gui_owner.QUESTION_WAITS               # the newer run's review: he typed since it began
SECOND = "the second run's\n"
WRITES_TWICE = WRITES + "@@TURN@@TOOL write_file old.txt\n" + SECOND + "@@END@@TURN@@DONE ok@@TURN@@DONE bye"
ANSWERS = ("changeset keep all", "changeset revert", "changeset review file by file")

pytestmark = [pytest.mark.wpe_row_budget(150), requires("enable-ai-agent-host")]


def _owed(tmp_path, engine, **more):
    """A run wrote old.txt, and its review waits while he is in his file."""
    if engine == "built-in":
        ws = Ws(tmp_path, **{"builtin": WRITES, **more})
    else:
        ws = Ws(tmp_path, "exits", **more)
    s = ws.start()
    ws.ask("first task")
    ws.owed()
    if engine == "built-in":                  # its run ends with its review: he leaves it for the chat, so it is owed
        ws.open_it()
        s.key(ALT.AI, delay=0.4)
        s.key("a", delay=0.6)
        assert wait_trace(s, ws.ai, REVIEW_WAITS, 30), ws.trace()[-1200:]
    in_his_file(s)
    ws.left = (ws.dir / "old.txt").read_text()
    assert ws.left != OLD
    return ws, s


def _type(s, words):
    """As a person types: a letter each eighth of a second."""
    for ch in words:
        s.key(ch, delay=0.12)


def _nothing_answered(ws):
    trace = ws.trace()
    assert not [a for a in ANSWERS if a in trace], "a letter of his answered the review:\n" + trace[-1200:]
    assert (ws.dir / "old.txt").read_text() == ws.left, "his typing changed a file on disk"


def _field(s):
    """The words in the task box, or None when no box is up."""
    rows = shown(s).splitlines()
    at = [i for i, r in enumerate(rows) if PROMPT in r]
    return rows[at[0] + 1] if at else None


def _box_with(s, words):
    assert wait_until(s, lambda: words in (_field(s) or ""), 20, what="the task box with his words"), shown(s)


def _ask_for_a_task(s):
    s.key(ALT.AI, delay=0.3)
    s.key("g", delay=0.05)


# @scenario SC-ai-review-asked-01
@pytest.mark.parametrize("engine", ["built-in", "hosted"])
@pytest.mark.parametrize("pause", PAUSES)
@pytest.mark.parametrize("words", WORDS)
def test_he_gets_the_prompt_he_asked_for_and_the_review_after_it_takes_no_letter(tmp_path, engine, pause, words):
    """Alt-A g opens the task box and his words are in it.  After his Enter the review comes first, and what he
    types on answers nothing: it stands in the box behind his task once he has opened and answered the review."""
    ws, s = _owed(tmp_path, engine)
    with s:
        _ask_for_a_task(s)
        s._drain(pause)
        _type(s, words)
        _box_with(s, words)
        _nothing_answered(ws)
        s.key("\r", delay=0.05)
        assert wait_trace(s, ws.ai, UNASKED, 30), ws.trace()[-1200:]
        s._drain(pause)
        _type(s, words + "\r")
        _nothing_answered(ws)
        row = shown(s).splitlines()[-1]
        assert "Alt-A O answers it" in row and "Esc leaves it" in row, row
        s.open_question_by_key()
        ws.answer("r")
        ws.is_put_back()
        _box_with(s, "%s %s" % (words, words))


# @scenario SC-ai-review-asked-02
@pytest.mark.parametrize("engine", ["built-in", "hosted"])
@pytest.mark.parametrize("words", WORDS)
@pytest.mark.parametrize("key", ["g", "a"])
def test_alt_a_and_a_letter_at_the_open_review_does_what_the_key_does(tmp_path, engine, words, key):
    """The review stands on the screen, opened by himself, and he presses Alt-A g or Alt-A a: the task box or the
    chat opens, his words go there, and the review waits on, unanswered, until he opens it."""
    ws, s = _owed(tmp_path, engine)
    with s:
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        s.key(ALT.AI, delay=1.5)
        s.key(key, delay=0.8)
        _type(s, words)
        if key == "g":
            _box_with(s, words)
            s.key(ESC, delay=0.8)
        else:
            assert wait_screen(s, "> %s" % words, 20), shown(s)
        _nothing_answered(ws)
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        ws.answer("r")
        ws.is_put_back()


# @scenario SC-ai-review-asked-03
@pytest.mark.parametrize("pause", PAUSES)
def test_build_and_fix_with_a_review_owed_takes_no_letter_either(tmp_path, pause):
    ws, s = _owed(tmp_path, "built-in")
    with s:
        s.key(ALT.AI, delay=0.3)
        s.key("b", delay=0.05)
        assert wait_trace(s, ws.ai, UNASKED, 30), ws.trace()[-1200:]
        s._drain(pause)
        _type(s, WORDS[0])
        _nothing_answered(ws)
        s.open_question_by_key()
        ws.answer("a")
        assert wait_trace(s, ws.ai, "changeset keep all", 20), ws.trace()[-800:]
        _box_with(s, WORDS[0])


# @scenario SC-ai-review-asked-04
@pytest.mark.parametrize("words", ["refactor();", "a = 1;"])
def test_a_queued_task_opens_no_review_over_the_file_he_types_in(tmp_path, words):
    """The chat answers slowly, his task waits behind it, and he types in his file.  When the task's turn comes the
    review waits on the bottom row: his letters are in his file, and the task is in its box after the review."""
    ws, s = _owed(tmp_path, "built-in", **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 4000))
    with s:
        s.key(ALT.AI, delay=0.4)
        s.key("a", delay=0.6)
        s.key("a question\r", delay=0.3)
        _ask_for_a_task(s)
        s._drain(0.6)
        _type(s, "the queued task\r")
        in_his_file(s)
        assert wait_until(s, lambda: "first the review of what" in " ".join(shown(s).split()), 40, what="the task's turn"), \
            shown(s) + ws.trace()[-1200:]
        _type(s, words)
        _nothing_answered(ws)
        assert UNASKED not in ws.trace(), "the review opened over his file"
        assert words in shown(s), "his letters are not in his file:\n" + shown(s)
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        ws.answer("a")
        _box_with(s, "the queued task")


# @scenario SC-ai-review-asked-05
@pytest.mark.parametrize("engine", ["built-in", "hosted"])
def test_esc_leaves_the_review_for_later_and_his_task_can_start(tmp_path, engine):
    """He is never locked in: Esc keeps and reverts nothing, his task is in its box, and one Enter starts it with
    one sentence about the review, which comes back when that task is over."""
    ws, s = _owed(tmp_path, engine)
    with s:
        _ask_for_a_task(s)
        s._drain(0.6)
        _type(s, WORDS[0] + "\r")
        assert wait_trace(s, ws.ai, UNASKED, 30), ws.trace()[-1200:]
        s.key(ESC, delay=0.3)
        _box_with(s, WORDS[0])
        _nothing_answered(ws)
        s.key("\r", delay=0.3)
        started = "agent task=" + WORDS[0] if engine == "built-in" else "host send"
        n = 1 if engine == "built-in" else 2
        assert wait_trace(s, ws.ai, started, 60, count=n), shown(s) + ws.trace()[-1200:]
        assert "changeset put aside kept=1" in ws.trace(), ws.trace()[-1200:]
        assert not re.search("changeset (keep all|revert)", ws.trace()), ws.trace()[-1200:]
        if engine == "built-in":              # a hosted session goes on, and is reviewed first
            assert wait_until(s, lambda: "review left files=" in ws.trace(), 60, what="the older review"), ws.trace()[-1200:]


# @scenario SC-ai-review-asked-08
@pytest.mark.parametrize("engine", ["built-in", "hosted"])
@pytest.mark.parametrize("then", ["the-same-session", "the-next-start"])
def test_esc_leaves_a_review_he_opened_himself_for_later_too(tmp_path, engine, then):
    """Only a keeps and only r reverts: Esc takes nothing away, whoever opened the review.  It waits on the bottom
    row, and r puts his files back, now or at the next start."""
    ws, s = _owed(tmp_path, engine)
    with s:
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        assert "Esc = later" in shown(s), shown(s)
        s.key(ESC, delay=0.8)
        _nothing_answered(ws)
        assert wait_until(s, lambda: "Alt-A O" in shown(s).splitlines()[-1], 20, what="the bottom row"), shown(s)
        if then == "the-same-session":
            s.open_question_by_key()
            ws.opens(count=reviews + 2)
            ws.answer("r")
            ws.is_put_back()
            return
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(20) is not None
    with ws.start() as s:
        assert wait_screen(s, "for your review", 20), shown(s)
        ws.open_it()
        ws.answer("r")
        ws.is_put_back()


# @scenario SC-ai-review-asked-09
@pytest.mark.parametrize("then", ["the-same-session", "the-next-start"])
def test_esc_in_the_file_by_file_review_leaves_the_rest_and_his_answer_stands(tmp_path, then):
    """He says y to one file of two and Esc at the other: the one he answered is not listed again and r does not
    take it back, the other waits for later."""
    ws, s = _owed(tmp_path, "hosted")
    with s:
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        s.key("f", delay=1.5)
        kept, other = ("made1.txt", "old.txt") if "keep made1.txt ?" in shown(s) else ("old.txt", "made1.txt")
        assert "keep %s ?" % kept in shown(s), shown(s)
        s.key("\r", delay=1.5)
        assert "keep %s ?" % other not in shown(s), "an Enter answered for the file:\n" + shown(s)
        assert "y = keep, n = revert, Esc = later" in shown(s).splitlines()[-1], shown(s)
        s.key("y", delay=1.5)
        assert "keep %s ?" % other in shown(s), shown(s)
        s.key(ESC, delay=1.0)
        assert "1 file left for later" in shown(s), shown(s)
        if then == "the-next-start":
            assert wait_until(s, lambda: "changeset kept files=1" in ws.trace(), 30, what="the list without it"), ws.trace()[-900:]
            s.kill_editor(signal.SIGKILL)
            assert s.ended_within(20) is not None
        else:
            _the_other_file_alone(ws, s, other, kept, reviews + 2)
            return
    with ws.start() as s:
        assert wait_screen(s, "1 file waits for your review", 20), shown(s)
        _the_other_file_alone(ws, s, other, kept, 1)


def _the_other_file_alone(ws, s, other, kept, count):
    """The review lists @other and not @kept, and r takes back @other's change alone."""
    s.open_question_by_key()
    ws.opens(count=count)
    rows = shown(s).rsplit("=== AI changeset", 1)[1]
    assert "%s:" % other in rows and "%s:" % kept not in rows, shown(s)
    ws.answer("r")
    assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
    old, made = (ws.dir / "old.txt").read_text(), (ws.dir / "made1.txt").exists()
    assert (old, made) == ((ws.left, False) if kept == "old.txt" else (OLD, True)), (old, made)


# @scenario SC-ai-review-asked-11
@pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
@pytest.mark.parametrize("answer,end", [("a", SECOND), ("r", OLD)], ids=["he-kept-the-newer", "he-reverted-the-newer"])
def test_r_on_the_older_of_two_reviews_of_one_file(tmp_path, answer, end, git):
    """Two runs wrote one file, and he answers the newer review first.  What he kept of it is his: r on the older
    leaves it and says why.  What he reverted went back to the first run's text: r on the older gives him his own."""
    ws, s = _owed(tmp_path, "built-in", git=git, builtin=WRITES_TWICE)
    with s:
        _ask_for_a_task(s)
        s._drain(0.6)
        _type(s, "again\r")
        assert wait_trace(s, ws.ai, UNASKED, 30), ws.trace()[-1200:]
        s.key(ESC, delay=0.3)
        _box_with(s, "again")
        reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
        waits = ws.trace().count(REVIEW_LINE)
        s.key("\r", delay=0.3)
        assert wait_trace(s, ws.ai, REVIEW_LINE, 60, count=waits + 1), ws.trace()[-1200:]
        assert (ws.dir / "old.txt").read_text() == SECOND
        s.open_question_by_key()
        ws.opens(count=reviews + 1)
        ws.answer(answer)
        if answer == "r":                     # a revert can be taken back until his next task: the older waits for it
            assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40), ws.trace()[-800:]
            assert (ws.dir / "old.txt").read_text() == ws.left
            ws.ask("bye")
        assert wait_trace(s, ws.ai, "review left files=1", 60), ws.trace()[-1200:]
        reverts = ws.trace().count(gui_owner.REVERT_ALL_DONE)
        s.open_question_by_key()
        ws.opens(count=reviews + 2)
        ws.answer("r")
        assert wait_trace(s, ws.ai, gui_owner.REVERT_ALL_DONE, 40, count=reverts + 1), ws.trace()[-800:]
        assert (ws.dir / "old.txt").read_text() == end, shown(s)
        if answer == "a":
            assert wait_until(s, lambda: pane_says("\n".join(pane_rows_drawn(s, "AI")), "it was changed since. r leaves it."),
                              20, what="why the file stays"), shown(s)


# @scenario SC-ai-review-asked-07
@pytest.mark.parametrize("pause", PAUSES)
@pytest.mark.parametrize("words", WORDS)
def test_the_review_after_the_end_of_a_hosted_session_takes_no_letter(tmp_path, pause, words):
    """Esc on the empty task box ends the session.  He asked for the end and not for the review it brings, so what
    he types on answers nothing until he opens it."""
    ws = Ws(tmp_path)
    with ws.start() as s:
        ws.ask("first task")
        assert wait_trace(s, ws.ai, "host result", 60), ws.trace()[-1200:]
        ws.left = (ws.dir / "old.txt").read_text()
        _ask_for_a_task(s)
        s._drain(0.8)
        s.key(ESC, delay=0.05)
        assert wait_trace(s, ws.ai, UNASKED, 30), ws.trace()[-1200:]
        s._drain(pause)
        _type(s, words)
        _nothing_answered(ws)
        s.open_question_by_key()
        ws.answer("r")
        ws.is_put_back("made1.txt")


# @scenario SC-ai-review-asked-06
def test_a_click_on_the_review_opens_it_to_his_answer(tmp_path):
    ws, s = _owed(tmp_path, "built-in")
    with s:
        _ask_for_a_task(s)
        s._drain(0.6)
        _type(s, "another\r")
        assert wait_trace(s, ws.ai, UNASKED, 30), ws.trace()[-1200:]
        rows = shown(s).splitlines()
        y = next(i for i, r in enumerate(rows) if "old.txt:" in r)
        at = (rows[y].index("old.txt:") + 1, y + 1)
        s.key("\033[<0;%d;%dM" % at, delay=0.2)
        s.key("\033[<0;%d;%dm" % at, delay=0.3)
        assert wait_trace(s, ws.ai, "question armed", 20), ws.trace()[-800:]
        ws.answer("r")
        ws.is_put_back()
