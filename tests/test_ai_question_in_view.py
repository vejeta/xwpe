"""A question of the assistant that he goes to is on the screen, however much stands above it in the pane.

He wrote in his file while the chat went on, and the question waited for him.  His key, or a
click, takes him to it: the pane shows its question, not the first rows of a long talk, since
the next key he presses answers it.  While it is open the wheel and the page keys scroll the
pane as they do at any other time.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_in_view.py
"""
import pytest
from build_config import requires
from test_ai_box_clicks import cell_of, click
from test_ai_box_clicks_aim import ARMED, WHEEL_UP, report
from test_ai_pane_clicks import ANSWER_S, quiet
from test_ai_pane_clicks_aim import CLICKED, UNCUT_COLS, WEB_ON, web, web_asked
from test_ai_question_typed_text import NOT_ON, asked_while_he_types
from test_ai_second_kinds import KINDS, Run
from wpe_driver import ALT, wait_until

pytestmark = requires("enable-ai")

ROWS_ABOVE = 60                     # more than the pane shows
LONG = "".join("line %d of the answer\n" % i for i in range(ROWS_ABOVE))
FIRST, LAST = "line 0 of the answer", "line %d of the answer" % (ROWS_ABOVE - 1)
YES = "y = enable web access"
PAGE_UP = "\x1b[5~"
PAGES_TO_THE_TOP = 12


def in_view(r, words):
    return wait_until(r.s, lambda: words in r.scr(), ANSWER_S, what=words)


def scrolled(r, up, over=YES):
    """He turns the wheel over the answers, or presses the page key: the rows above come, and nothing is answered."""
    s = r.s
    before = r.scr()
    if up == "wheel":
        report(s, WHEEL_UP, cell_of(s, over))
    else:
        s.key(PAGE_UP)
    assert wait_until(s, lambda: r.scr() != before, ANSWER_S, what="the rows above"), r.scr()
    assert CLICKED not in r.ai() and ARMED not in r.ai(), r.ai()[-600:]


# @scenario SC-ai-question-in-view-02
@pytest.mark.parametrize("up", ["wheel", "page"])
def test_he_reads_what_stands_above_an_open_question_and_a_yes_brings_it_back(tmp_path, monkeypatch, up):
    """The question is out of view when he presses y: it comes back, and only a y pressed at it answers."""
    r = web(tmp_path, monkeypatch, before=LONG)
    with r.s as s:
        web_asked(r)
        assert YES in r.scr(), r.scr()
        scrolled(r, up)
        for _ in range(PAGES_TO_THE_TOP):
            s.key(PAGE_UP)
        assert in_view(r, FIRST) and YES not in r.scr(), r.scr()
        quiet(s)
        s.key("y")
        assert in_view(r, YES), r.scr()
        assert WEB_ON not in r.ai(), "a question he did not see was answered:\n" + r.ai()[-600:]
        quiet(s)
        s.key("y")
        assert wait_until(s, lambda: WEB_ON in r.ai(), ANSWER_S, what="the answer"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-question-in-view-03
@pytest.mark.parametrize("key,runs", [("y", True), ("n", False)], ids=["y", "n"])
def test_a_command_he_scrolled_away_from_is_not_refused_for_him(tmp_path, monkeypatch, key, runs):
    reply, launch, answer = KINDS["run"]
    monkeypatch.setitem(KINDS, "run", (LONG + reply, launch, answer))
    r = Run(tmp_path, "run", cols=UNCUT_COLS)
    with r.s as s:
        web_asked(r)
        scrolled(r, "wheel", over="y = allow")
        for _ in range(PAGES_TO_THE_TOP):
            s.key(PAGE_UP)
        assert wait_until(s, lambda: "y = allow" not in r.scr(), ANSWER_S, what="the rows above"), r.scr()
        quiet(s)
        s.key(key)
        if runs:
            assert in_view(r, "y = allow") and not (r.ws / "ONE").exists(), r.scr()
            quiet(s)
            s.key(key)
        assert wait_until(s, lambda: r.answered() if runs else "denied" in r.scr(), ANSWER_S,
                          what="the answer"), r.scr() + r.ai()[-600:]
        assert (r.ws / "ONE").exists() == runs


# @scenario SC-ai-question-in-view-01
@pytest.mark.parametrize("way", ["key", "click"])
def test_a_question_he_goes_to_is_on_the_screen_under_a_long_talk(tmp_path, monkeypatch, way):
    r = web(tmp_path, monkeypatch, before=LONG)
    with r.s as s:
        asked_while_he_types(r, "ab")
        if way == "key":
            s.key(ALT.AI)
            s.key("o")
        else:
            click(s, cell_of(s, "y = enable"))
        assert wait_until(s, lambda: ARMED in r.ai(), ANSWER_S, what="the way to it"), r.ai()[-600:]
        quiet(s)
        assert YES in r.scr() and FIRST not in r.scr(), r.scr()
        assert WEB_ON not in r.ai() and NOT_ON not in r.ai(), r.ai()[-600:]
        click(s, cell_of(s, "y = enable"))
        assert wait_until(s, lambda: WEB_ON in r.ai(), ANSWER_S, what="the answer"), r.scr() + r.ai()[-600:]
