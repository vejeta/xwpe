"""While a question of the assistant waits in the pane, the mouse goes on working beside its answers.

He scrolls the pane with its scroll bar to read what he is asked about, selects a part of it and
copies it, and puts the cursor, a selection and a paste in his own file.  None of it answers the
question, and a letter typed after a click in the file is the file's.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_mouse.py
"""
import pytest
from build_config import requires
from test_ai_box_clicks import cell_of, click, press, release
from test_ai_box_clicks_aim import ARMED, report
from test_ai_pane_clicks import ANSWER_S, quiet
from test_ai_pane_clicks_aim import CLICKED, WEB_ON, web, web_asked
from test_ai_question_in_view import LONG, in_view
from test_ai_question_typed_text import NOT_ON, SEED, UNARMED, asked_while_he_types
from wpe_driver import ALT, wait_until

pytestmark = requires("enable-ai")

HELD_MOVES = 32                     # a move with the left button down, as the terminal reports it
COPY, PASTE = "\x03", "\x16"
ARROW_UP, ARROW_DOWN, THUMB = "^", "v", "▮"
ARROW_CLICKS = 12
YES = "y = enable"
ASKED = "query is sent"             # words of the question's text, in one row at any width used here
WORD = "main"
FILE_ROWS = 30                      # more than its window shows


def unanswered(r):
    assert CLICKED not in r.ai() and WEB_ON not in r.ai() and NOT_ON not in r.ai(), r.ai()[-600:]


def answers_yes(r):
    quiet(r.s)
    r.s.key("y")
    assert wait_until(r.s, lambda: WEB_ON in r.ai(), ANSWER_S, what="the answer"), r.scr() + r.ai()[-600:]


def drag(s, start, end):
    """He presses at @start, moves with the button down and lets it go at @end."""
    press(s, start)
    report(s, HELD_MOVES, ((start[0] + end[0]) // 2, end[1]))
    report(s, HELD_MOVES, end)
    release(s, end)


def bar(s):
    """The scroll bar of the window in front, the one that shows it: its column, and the rows of its arrows and thumb."""
    rows = s.display()
    col = max(len(row.rstrip()) for row in rows) - 1
    marks = {row[col]: y for y, row in enumerate(rows) if len(row) > col and row[col] in (ARROW_UP, ARROW_DOWN, THUMB)}
    return col, marks[ARROW_UP], marks[ARROW_DOWN], marks[THUMB]


def over(s, words):
    """The cells a drag over @words begins and ends at."""
    x, y = cell_of(s, words)
    return (x, y), (x + len(words), y)


def file_says(r, words):
    assert wait_until(r.s, lambda: any(words in row for row in r.s.display()), ANSWER_S, what=words), r.scr()


# @scenario SC-ai-question-mouse-01
@pytest.mark.parametrize("way", ["arrow", "thumb", "track"])
def test_the_scroll_bar_of_the_pane_shows_what_stands_above_the_question(tmp_path, monkeypatch, way):
    r = web(tmp_path, monkeypatch, before=LONG)
    with r.s as s:
        web_asked(r)
        col, top, _, thumb = bar(s)
        if way == "arrow":
            for _ in range(ARROW_CLICKS):
                click(s, (col, top))
        elif way == "thumb":
            drag(s, (col, thumb), (col, top))
        else:
            click(s, (col, top + 1))
            click(s, (col, top + 1))
        assert wait_until(s, lambda: YES not in r.scr() and "of the answer" in r.scr(), ANSWER_S,
                          what="the rows above"), r.scr()
        unanswered(r)
        quiet(s)
        s.key("y")
        assert in_view(r, YES), r.scr()
        unanswered(r)
        answers_yes(r)


# @scenario SC-ai-question-mouse-02
@pytest.mark.parametrize("opened", [True, False], ids=["open", "waiting"])
def test_he_copies_words_of_the_question_into_his_file(tmp_path, monkeypatch, opened):
    r = web(tmp_path, monkeypatch)
    with r.s as s:
        if opened:
            web_asked(r)
            s.goes_to_questions = False         # he goes to his file, and stays there
        else:
            asked_while_he_types(r, "ab")
        drag(s, *over(s, ASKED))
        unanswered(r)
        s.key(COPY)
        click(s, (cell_of(s, SEED.strip())[0], cell_of(s, SEED.strip())[1]))
        s.key(PASTE)
        file_says(r, ASKED + SEED.strip())
        s.key("yn")
        file_says(r, ASKED + "yn" + SEED.strip())
        unanswered(r)
        s.key(ALT.AI)
        s.key("o")
        answers_yes(r)


# @scenario SC-ai-question-mouse-03
def test_he_works_in_his_file_with_the_mouse_while_the_question_waits(tmp_path, monkeypatch):
    r = web(tmp_path, monkeypatch)
    with r.s as s:
        asked_while_he_types(r, "ab")
        drag(s, *over(s, WORD))
        s.key(COPY)
        s.key("zz")
        file_says(r, WORD + "zz(")
        at = cell_of(s, "return")
        click(s, at)
        s.key(PASTE)
        file_says(r, WORD + "return")
        assert ARMED not in r.ai() and UNARMED in r.ai(), r.ai()[-600:]
        unanswered(r)


# @scenario SC-ai-question-mouse-04
def test_the_scroll_bar_of_his_file_scrolls_it_while_the_question_waits(tmp_path, monkeypatch):
    r = web(tmp_path, monkeypatch)
    with r.s as s:
        asked_while_he_types(r, "ab")
        s.key("\r" * FILE_ROWS)
        assert wait_until(s, lambda: cell_of(s, SEED.strip()) and bar(s)[3] > bar(s)[1] + 1, ANSWER_S,
                          what="the end of his file"), r.scr()
        col, top, _, thumb = bar(s)
        drag(s, (col, thumb), (col, top))
        assert wait_until(s, lambda: not cell_of(s, SEED.strip()), ANSWER_S, what="the rows above"), r.scr()
        assert ARMED not in r.ai(), r.ai()[-600:]
        unanswered(r)
