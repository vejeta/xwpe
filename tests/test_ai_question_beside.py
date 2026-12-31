"""Nothing he does beside a question of the assistant answers it, whatever happens before he lets the button go.

A drag that begins in his file, in the pane or on the scroll bar and ends on an answer, a screen that gets a
new size under the held button, the marks of the windows, and the middle button in his file.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_beside.py
"""
import os

import pytest
from build_config import requires
from test_ai_box_clicks import cell_of, click, press, release
from test_ai_box_clicks_aim import ARMED, MIDDLE, report
from test_ai_pane_clicks import ANSWER_S, quiet
from test_ai_pane_clicks_aim import CLICKED, UNCUT_COLS, web, web_asked
from test_ai_question_in_view import LONG
from test_ai_question_mouse import COPY, HELD_MOVES, WORD, YES, answers_yes, bar, drag, file_says, over, unanswered
from test_ai_question_mouse import PASTE as PASTE_KEY
from test_ai_question_typed_text import HIS_FILE, OVER_HIS_FILE, PACE_S, QUESTION_S, SEED, asked_while_he_types
from test_ai_second_kinds import Run
from wpe_driver import ALT, WAITING_REVIEW, wait_until

pytestmark = requires("enable-ai")

NARROWER = 100
MARKS = "□✕⚙"                    # what a window's frame has to close or zoom it


def waiting_or_open(r, opened):
    if opened:
        web_asked(r)
        r.s.goes_to_questions = False
    else:
        asked_while_he_types(r, "ab")


def goes_to_it_and_says_yes(r):
    r.s.key(ALT.AI)
    r.s.key("o")
    answers_yes(r)


# @scenario SC-ai-question-beside-01
@pytest.mark.parametrize("start", ["file", "bar", "question", "edge", "file-edge"])
@pytest.mark.parametrize("opened", [True, False], ids=["open", "waiting"])
def test_a_drag_from_beside_the_answers_to_one_of_them_answers_nothing(tmp_path, monkeypatch, start, opened):
    r = web(tmp_path, monkeypatch, before=LONG)
    with r.s as s:
        waiting_or_open(r, opened)
        yes = cell_of(s, YES)
        if start == "file":
            begin = cell_of(s, SEED.strip())
        elif start == "bar":
            col, top, _, _ = bar(s)
            begin = (col, top)
        elif start == "question":
            begin = (yes[0], yes[1] - 1)
        elif start == "file-edge":              # where its scroll bar is when it is in front
            begin = (UNCUT_COLS - 1, cell_of(s, SEED.strip())[1] + 1)
        else:
            begin = (0, yes[1])
        armed = r.ai().count(ARMED)
        drag(s, begin, yes)
        quiet(s)
        unanswered(r)
        if start.startswith("file"):
            assert r.ai().count(ARMED) == armed, "the drag from his file took him to the question: " + r.ai()[-600:]
        goes_to_it_and_says_yes(r)


# @scenario SC-ai-question-beside-02
@pytest.mark.parametrize("start", ["file", "question"])
def test_a_screen_that_gets_narrower_under_the_held_button_answers_nothing(tmp_path, monkeypatch, start):
    r = web(tmp_path, monkeypatch)
    with r.s as s:
        web_asked(r)
        s.goes_to_questions = False
        yes = cell_of(s, YES)
        begin = cell_of(s, SEED.strip()) if start == "file" else (yes[0], yes[1] - 1)
        press(s, begin)
        report(s, HELD_MOVES, (begin[0] + 2, begin[1]))
        s.resize(NARROWER, 30)
        assert wait_until(s, lambda: cell_of(s, YES) and max(map(len, r.scr().split("\n"))) <= NARROWER, ANSWER_S,
                          what="the new size"), r.scr()
        yes = cell_of(s, YES)
        report(s, HELD_MOVES, yes)
        release(s, yes)
        quiet(s)
        unanswered(r)
        goes_to_it_and_says_yes(r)


# @scenario SC-ai-question-beside-05
def test_a_y_typed_with_the_button_held_in_his_file_is_a_letter_of_the_file(tmp_path, monkeypatch):
    r = web(tmp_path, monkeypatch)
    with r.s as s:
        web_asked(r)
        s.goes_to_questions = False
        yes = cell_of(s, YES)
        press(s, cell_of(s, SEED.strip()))
        s.key("y")
        report(s, HELD_MOVES, yes)
        release(s, yes)
        file_says(r, "y" + SEED.strip())
        quiet(s)
        unanswered(r)
        goes_to_it_and_says_yes(r)


# @scenario SC-ai-question-beside-03
def test_the_marks_of_the_windows_answer_nothing_and_close_nothing(tmp_path, monkeypatch):
    """The close and zoom marks of the pane and of his file, and the rows of the menu and of the keys."""
    r = web(tmp_path, monkeypatch)
    with r.s as s:
        web_asked(r)
        s.goes_to_questions = False
        rows = s.display()
        marks = [(x, y) for y, row in enumerate(rows) for x, c in enumerate(row) if c in MARKS]
        assert len(marks) >= 2, r.scr()
        for at in marks + [(1, 0), (1, len(rows) - 1)]:
            click(s, at)
            unanswered(r)
        assert cell_of(s, SEED.strip()), r.scr()
        goes_to_it_and_says_yes(r)


# @scenario SC-ai-question-beside-04
@pytest.mark.parametrize("kind", ["write", "review"])
def test_no_paste_goes_into_a_file_that_an_answer_would_write(tmp_path, kind):
    """The assistant asks to write the file he is in, or shows what it wrote there: Ctrl-V, the middle button and a
    click beside the words change nothing in it, and answer nothing."""
    env = {"XWPE_AI_MOCK_REPLY": OVER_HIS_FILE}
    r = Run(tmp_path, "review", cols=UNCUT_COLS, more_env=env)
    if kind == "write":
        os.link(r.ws / "t.c", r.ws / "second-name.c")   # it is asked about before it is written
    with r.s as s:
        s.goes_to_questions = False
        drag(s, *over(s, WORD))
        s.key(COPY)
        r.ask()
        s.key_at_his_pace(HIS_FILE, pace=PACE_S)
        words = "Write t.c ?" if kind == "write" else "keep all"
        waits = words if kind == "write" else WAITING_REVIEW
        assert wait_until(s, lambda: waits in r.scr(), QUESTION_S, what="the question"), r.scr() + r.ai()[-900:]
        if kind == "review":
            s.key(ALT.AI)
            s.key("o")
            assert wait_until(s, lambda: words in r.scr(), ANSWER_S, what="the review"), r.scr() + r.ai()[-900:]
        quiet(s)
        at = cell_of(s, SEED.strip())
        assert at, r.scr()
        if kind == "review":
            click(s, at)
        text, disk = [row for row in s.display() if SEED.strip() in row], (r.ws / "t.c").read_text()
        s.key(PASTE_KEY)
        report(s, MIDDLE, at)
        report(s, MIDDLE, at, "m")
        drag(s, at, cell_of(s, words))
        s.key(PASTE_KEY)
        quiet(s)
        assert [row for row in s.display() if SEED.strip() in row] == text, r.scr()
        assert (r.ws / "t.c").read_text() == disk
        assert CLICKED not in r.ai() and words in r.scr(), r.scr() + r.ai()[-600:]
