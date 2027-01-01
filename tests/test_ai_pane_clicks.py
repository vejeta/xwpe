"""A click on an answer written in the assistant's pane or in Messages is that answer's key.

The first-use notice, the review of what a run changed and the question about each of
its files are rows of text.  The words of the question that is open can be clicked;
the same words anywhere else are only text.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_pane_clicks.py
"""
import pytest
from wcwidth import wcwidth
from build_config import requires
from gui_owner import REVIEW_SETTLED
from test_ai_box_clicks import (RACE_PACE_S, answered, cell_of, click, opened, places, press, quiet_since,
                                release)
from test_ai_second_kinds import Run
from test_ai_box_clicks_aim import LEFT, MOTION, report
from test_ai_consent import ENV
from test_ai_review_typed import RETURN, T_NEW, T_ORIG, _env, _read, _trace_path, _workspace
from wpe_driver import (ALT, KEY_PGDN, OwnWaySession, WpeSession, open_the_waiting_question, wait_box_keys, wait_trace,
                        wait_until)

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
NOT_ENABLED = "not enabled"
MENU = "Ask (chat)"
ANSWER_S = 10
QUIET_S = 0.8
WIDE_NAME = "\u6f22\u5b57.c"


def screen_holds(s, holds, limit):
    return wait_until(s, lambda: holds("\n".join(s.display())), limit, what="the screen")


def quiet(s):
    """Longer than the question's second, with no key."""
    s.pause_at_his_pace(QUIET_S)
    s.pause_at_his_pace(QUIET_S)


def notice(tmp_path, cols):
    return WpeSession(str(tmp_path), SEED, env_extra=dict(ENV), cols=cols)


def open_notice(s):
    s.key(ALT.AI)
    assert screen_holds(s, lambda t: "= not now" in t or "not now" in t, ANSWER_S), "\n".join(s.display())
    quiet(s)


# @scenario SC-ai-pane-click-01
@pytest.mark.parametrize("cols", [40, 80, 132])
@pytest.mark.parametrize("words,said", [("y = enable", MENU), ("n / Esc", NOT_ENABLED), ("Esc = not", NOT_ENABLED)],
                         ids=["y", "n", "esc"])
def test_the_first_use_notice_is_answered_by_a_click(tmp_path, cols, words, said):
    with notice(tmp_path, cols) as s:
        open_notice(s)
        at = cell_of(s, words)
        assert at, "\n".join(s.display())
        click(s, at)
        assert screen_holds(s, lambda t: said in t, ANSWER_S), "\n".join(s.display())


# @scenario SC-ai-pane-click-02
def test_a_drag_and_a_click_beside_the_words_answer_nothing(tmp_path):
    with notice(tmp_path, 132) as s:
        open_notice(s)
        yes, no = cell_of(s, "y = enable"), cell_of(s, "n / Esc")
        click(s, (no[0] - 2, no[1]))                      # the blanks between two answers
        press(s, no)
        release(s, yes, RACE_PACE_S)
        report(s, LEFT, (yes[0], yes[1] - 2))             # begun in the text above
        report(s, MOTION, (yes[0] + 1, yes[1]))
        report(s, LEFT, yes, "m", RACE_PACE_S)
        shown = "\n".join(s.display())
        assert MENU not in shown and NOT_ENABLED not in shown, shown
        click(s, no)
        assert screen_holds(s, lambda t: NOT_ENABLED in t, ANSWER_S), "\n".join(s.display())


def review(tmp_path, cols, name="t.c", with_git=False):
    work = tmp_path / "ws"
    work.mkdir()
    _workspace(work, with_git)
    env = _env(work)
    if name != "t.c":
        (work / name).write_text(T_ORIG)
        env["XWPE_AI_MOCK_REPLY"] = env["XWPE_AI_MOCK_REPLY"].replace("/t.c\n", "/%s\n" % name)
    return work, OwnWaySession(str(work), T_ORIG, env_extra=env, filename="t.c", cols=cols)


def open_review(s, work):
    s.key(ALT.AI)
    s.key("g")
    s.key("change two files")
    s.key(RETURN, delay=1.0)
    open_the_waiting_question(s, 30)
    wait_box_keys(s, _trace_path(work), REVIEW_SETTLED)
    quiet(s)


# @scenario SC-ai-pane-click-03
@pytest.mark.parametrize("cols,words,said", [
    (40, "a = keep all", "changeset keep all"),
    (40, "Esc = later", "changeset review left"),
    (132, "a = keep all", "changeset keep all"),
    (132, "r = REVERT all", "changeset revert all"),
    (132, "Esc = later", "changeset review left")], ids=["a-40", "esc-40", "a-132", "r-132", "esc-132"])
def test_the_review_is_answered_by_a_click(tmp_path, cols, words, said):
    work, session = review(tmp_path, cols)
    with session as s:
        open_review(s, work)
        if cols == 40 and not cell_of(s, words):      # longer than the low window: the key scrolls its last rows in
            s.key(KEY_PGDN)
        at = cell_of(s, words)
        assert at, "\n".join(s.display())
        click(s, at)
        assert wait_trace(s, _trace_path(work), said, ANSWER_S), _read(_trace_path(work))[-800:]


# @scenario SC-ai-pane-click-04
@pytest.mark.parametrize("name", ["t.c", WIDE_NAME, "a  n = revert.c"], ids=["plain", "wide", "like-an-answer"])
def test_each_file_is_answered_by_a_click_behind_its_name(tmp_path, name):
    work, session = review(tmp_path, 132, name)
    with session as s:
        open_review(s, work)
        old = cell_of(s, "r = REVERT all")
        click(s, cell_of(s, "f = file by file"))
        assert screen_holds(s, lambda t: "y = keep" in t, ANSWER_S), "\n".join(s.display())
        quiet(s)
        if "keep u.c" in "\n".join(s.display()):          # the other file is asked about first
            s.key("y")
            assert screen_holds(s, lambda t: "keep " + name in t, ANSWER_S), "\n".join(s.display())
            quiet(s)
        rows = s.display()
        y = max(i for i, row in enumerate(rows) if "y = keep" in row)
        for x in range(rows[y].index("keep "), rows[y].index(" ?  y = keep")):
            if rows[y][x:].startswith("n = revert"):
                click(s, (x, y))                          # the name reads like an answer, and is none
        stale = cell_of(s, "r = REVERT all")              # the review's own row, answered already
        if stale:
            click(s, stale)
        assert old and "changeset revert all" not in _read(_trace_path(work))
        assert (work / name).read_text() == T_NEW, "a name or an old row answered"
        before = rows[y][:rows[y].rindex("n = revert")]
        click(s, (sum(max(wcwidth(ch), 0) for ch in before), y))
        assert screen_holds(s, lambda t: t.count("?  y = keep") >= 2 or "review done" in t, ANSWER_S)
        assert (work / name).read_text() == T_ORIG, "\n".join(s.display())


HALF_PAUSE_S = 0.65                                       # twice this is past the question's second


def test_the_click_that_opened_a_question_does_not_refuse_the_next_one(tmp_path):
    """The click on "Alt-A O to answer" opens it; a second click on that cell, after a full quiet second,
    is the answer that now lies there."""
    r = Run(tmp_path, "write", cols=100)
    with r.s as s:
        opened(r)
        yes_x, yes_y, _ = places(r.ai())["y"]
        s.key_at_his_pace("x", pace=RACE_PACE_S)          # a letter for something else: the box sleeps
        assert wait_until(s, lambda: cell_of(s, "O to answer"), ANSWER_S, what="the sleeping row"), r.scr()
        quiet_since(r, "unarmed")
        x, y, width = places(r.ai())["opens"]
        at = (yes_x, yes_y)                               # the yes will lie here again
        assert y == yes_y and x <= yes_x < x + width, r.ai()[-600:]
        click(s, at)
        assert wait_until(s, lambda: cell_of(s, "y allow"), ANSWER_S, what="the answers"), r.scr()
        quiet_since(r, "question armed")
        s.pause_at_his_pace(HALF_PAUSE_S)
        s.pause_at_his_pace(HALF_PAUSE_S)
        click(s, at)
        assert wait_until(s, lambda: answered(r), ANSWER_S, what="the answer"), r.scr() + r.ai()[-600:]
