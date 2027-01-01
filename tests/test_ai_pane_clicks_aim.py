"""No answer of a question written as text is given by a click that was not aimed at it.

The words of the question's row said by the assistant itself, a screen that changes under
the held button, an answer over two rows, letters of no width before the words, a window
too narrow for the row.  Then the questions that tests/test_ai_pane_clicks.py leaves out:
web access, a file that stays, the way back from a revert, and the commit.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_pane_clicks_aim.py
"""
import re

import pytest
from build_config import requires
from test_ai_box_clicks import RACE_PACE_S, cell_of, click, press, quiet_since, release
from test_ai_box_clicks_aim import LEFT, MOTION, REPORT, WHEEL_UP, report
from test_ai_pane_clicks import (ANSWER_S, MENU, NOT_ENABLED, notice, open_notice, open_review, quiet, review,
                                 screen_holds)
from test_ai_review_typed import T_NEW, T_ORIG, _read, _trace_path
from test_ai_second_kinds import KINDS, QUIET, Run, SETTLED
from wpe_driver import ALT, KEY_PGDN, open_the_waiting_question, wait_trace, wait_until

pytestmark = requires("enable-ai")

WEB_ROW = "Enter / y = enable web access      n / Esc = not now"
WEB_ON = "chat web access enabled"
WEB_OFF = "web access not enabled"
CLICKED = "question answer clicked"
UNCUT_COLS = 132
SPLITS_THE_NO = 56          # the notice's row ends in "= not" and "now" is on the next one
ZERO_WIDTH_NAME = "e\u0301a\u0301.c"


def web(tmp_path, monkeypatch, before="", cols=UNCUT_COLS, more_env=None):
    """The question about web access is about to open, behind a reply that begins with @before."""
    reply, launch, key = KINDS["web"]
    monkeypatch.setitem(KINDS, "web", (before + reply, launch, key))
    return Run(tmp_path, "web", cols=cols, more_env=more_env)


def web_asked(r):
    r.ask()
    assert wait_until(r.s, lambda: SETTLED in r.ai(), 40, what="the question"), r.ai()[-600:]
    quiet_since(r, SETTLED)


def all_cells(s, words):
    """Where @words stand on the screen, from the top."""
    return [(row.index(words), y) for y, row in enumerate(s.display()) if words in row]


# @scenario SC-ai-pane-aim-01
@pytest.mark.parametrize("words,said", [("y = enable", WEB_ON), ("n / Esc", WEB_OFF), ("Enter / y", WEB_ON)],
                         ids=["y", "n", "enter"])
def test_web_access_is_answered_by_a_click(tmp_path, monkeypatch, words, said):
    r = web(tmp_path, monkeypatch)
    with r.s as s:
        web_asked(r)
        click(s, cell_of(s, words))
        assert wait_until(s, lambda: said in r.ai() + r.scr(), ANSWER_S, what="the answer"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-pane-aim-02
def test_the_same_words_in_the_reply_are_only_text(tmp_path, monkeypatch):
    r = web(tmp_path, monkeypatch, "ANSWER " + WEB_ROW + "\n" + WEB_ROW + "@@TURN@@")
    with r.s as s:
        s.resize(UNCUT_COLS, 60)                          # the reply is in sight above the question
        r.ask()
        assert wait_until(s, lambda: len(all_cells(s, "y = enable")) >= 2, 40, what="the reply"), r.scr()
        quiet(s)
        web_asked(r)
        rows = all_cells(s, "y = enable")
        assert len(rows) >= 2, r.scr()
        for at in rows[:-1]:
            click(s, at)
            s.pause_at_his_pace(RACE_PACE_S)
        assert CLICKED not in r.ai() and WEB_ON not in r.ai(), r.ai()[-600:]
        quiet(s)
        click(s, rows[-1])
        assert wait_until(s, lambda: WEB_ON in r.ai(), ANSWER_S, what="the answer"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-pane-aim-03
@pytest.mark.parametrize("cols,rows", [(100, 24), (132, 18), (60, 20)])
def test_a_screen_that_changes_under_the_held_button_answers_nothing(tmp_path, cols, rows):
    with notice(tmp_path, UNCUT_COLS) as s:
        open_notice(s)
        at = cell_of(s, "y = enable")
        press(s, at)
        s.resize(cols, rows)
        release(s, (min(at[0], cols - 1), min(at[1], rows - 1)), RACE_PACE_S)
        shown = "\n".join(s.display())
        assert MENU not in shown and NOT_ENABLED not in shown, shown
        quiet(s)
        now = cell_of(s, "y = enable")
        assert now, shown
        click(s, now)                                     # its words are followed to where they stand now
        assert screen_holds(s, lambda t: MENU in t, ANSWER_S), "\n".join(s.display())


# @scenario SC-ai-pane-aim-04
def test_a_click_in_the_first_second_answers_nothing(tmp_path, monkeypatch):
    r = web(tmp_path, monkeypatch)
    with r.s as s:
        r.ask()
        assert wait_until(s, lambda: SETTLED in r.ai(), 40, what="the question"), r.ai()[-600:]
        row, col = [int(n) for n in re.findall(r"in text: y row=(\d+) col=(\d+)", r.ai())[-1]]
        s.key_at_his_pace(REPORT % (LEFT, col + 1, row + 1, "M") + REPORT % (LEFT, col + 1, row + 1, "m"), pace=RACE_PACE_S)
        said = r.ai()[r.ai().rfind(SETTLED):]
        assert CLICKED in said, said
        second_was_over = QUIET in said[:said.index(CLICKED)]          # a machine slower than the question's second
        assert WEB_ON not in said or second_was_over, said


# @scenario SC-ai-pane-aim-05
def test_an_answer_over_two_rows_is_one_answer(tmp_path):
    with notice(tmp_path, SPLITS_THE_NO) as s:
        s.key(ALT.AI)
        assert screen_holds(s, lambda t: "n / Esc" in t, ANSWER_S), "\n".join(s.display())
        quiet(s)
        rows = s.display()
        y = max(i for i, row in enumerate(rows) if "n / Esc" in row)
        assert "not now" not in rows[y] and "now" in rows[y + 1], "\n".join(rows)
        click(s, (rows[y + 1].index("now"), y + 1))
        assert screen_holds(s, lambda t: NOT_ENABLED in t, ANSWER_S), "\n".join(s.display())


# @scenario SC-ai-pane-aim-06
def test_the_wheel_and_a_drag_over_the_answers_say_nothing(tmp_path):
    with notice(tmp_path, UNCUT_COLS) as s:
        open_notice(s)
        yes, no = cell_of(s, "y = enable"), cell_of(s, "n / Esc")
        report(s, WHEEL_UP, yes)
        report(s, LEFT, yes)
        for x in range(yes[0], no[0] + 1, 4):
            report(s, MOTION, (x, yes[1]))
        report(s, LEFT, no, "m", RACE_PACE_S)
        shown = "\n".join(s.display())
        assert MENU not in shown and NOT_ENABLED not in shown, shown


REVIEW_OPENS = "changeset review settled"
STARTS_ABOVE = "question shows its rows from the first"    # it has more rows than Messages shows
KEYS_BELOW = "a keep, r revert, f by file, Esc later"       # the bottom row then, while its answers are out of view


def to_the_answers(s, work):
    """A review longer than a narrow Messages begins at its first row and the bottom row names its keys; the answers
    he clicks are a PgDn further."""
    trace = _read(_trace_path(work))
    if STARTS_ABOVE in trace[trace.rindex(REVIEW_OPENS):]:
        assert KEYS_BELOW in s.display()[-1], "\n".join(s.display())
        while "Esc = later" not in "\n".join(s.display()):
            before = s.display()
            s.key(KEY_PGDN)
            assert s.display() != before, "PgDn shows no more:\n" + "\n".join(before)
        quiet(s)


def file_question(s):
    """The review stands: go to its files, and past the one that is not the test's."""
    click(s, cell_of(s, "f = file by file"))
    assert screen_holds(s, lambda t: "y = keep" in t, ANSWER_S), "\n".join(s.display())
    quiet(s)


# @scenario SC-ai-pane-aim-07
def test_letters_without_a_width_before_the_words_move_no_answer(tmp_path):
    work, session = review(tmp_path, UNCUT_COLS, ZERO_WIDTH_NAME)
    with session as s:
        open_review(s, work)
        file_question(s)
        if "keep u.c" in "\n".join(s.display()):
            s.key("y")
            quiet(s)
        text = _read(_trace_path(work))
        row, col, w = [int(n) for n in re.findall(r"question answer in text: n row=(\d+) col=(\d+)\+(\d+)", text)[-1]]
        cells = "".join(s.screen.buffer[row][x].data for x in range(col, col + w))
        assert cells == "n = revert", "\n".join(s.display())
        click(s, (col, row))
        assert wait_until(s, lambda: (work / ZERO_WIDTH_NAME).read_text() == T_ORIG, ANSWER_S, what="the file")


# @scenario SC-ai-pane-aim-08
def test_in_a_narrow_messages_every_answer_is_read_and_clicked(tmp_path):
    work, session = review(tmp_path, 40)
    with session as s:
        open_review(s, work)
        to_the_answers(s, work)
        shown = "\n".join(s.display())
        for words in ("a = keep all", "r = REVERT all", "f = file by file", "Esc = later"):
            assert cell_of(s, words), words + " is not on the screen:\n" + shown
        file_question(s)
        assert cell_of(s, "n = revert"), "\n".join(s.display())
        click(s, cell_of(s, "n = revert"))
        assert wait_until(s, lambda: T_ORIG in ((work / "t.c").read_text(),) or not (work / "u.c").exists()
                          or (work / "u.c").read_text() != T_NEW, ANSWER_S, what="a file"), "\n".join(s.display())


def answers_drawn(s, trace):
    """What the open question's answers look like on the screen: their key, their words and their first cell."""
    opened = trace[:trace.rindex(SETTLED)]
    last = opened.rfind("question answer in text: ")
    assert last >= 0, "no answer was looked for in the text:\n" + opened[-800:]
    out = {}
    for line in reversed(opened[:opened.index("\n", last)].splitlines()):
        found = re.match(r"question answer in text: (\S+) row=(\d+) col=(\d+)\+(\d+)", line)
        if not found:
            break
        key, row, col, w = found[1], *(int(n) for n in found.groups()[1:])
        words = "".join(s.screen.buffer[row][x].data for x in range(col, col + w))
        out[key] = (words + out[key][0] if key in out else words, (col, row))
    return out


LONG_NAMES = {"long": "a_file_with_a_long_name_that_no_narrow_window_holds.c",
              "wide": "\u6f22\u5b57" * 9 + ".c", "accents": "e\u0301\u00f1" * 14 + ".c"}


# @scenario SC-ai-pane-aim-15
@pytest.mark.parametrize("name", list(LONG_NAMES), ids=list(LONG_NAMES))
@pytest.mark.parametrize("cols", [40, 41, 56, 80])
def test_behind_a_long_name_both_answers_are_whole_and_clicked(tmp_path, cols, name):
    name = LONG_NAMES[name]
    work, session = review(tmp_path, cols, name)
    with session as s:
        open_review(s, work)
        to_the_answers(s, work)
        for words in ("a = keep all", "r = REVERT all", "f = file by file", "Esc = later"):
            assert cell_of(s, words), words + " is not whole on the screen:\n" + "\n".join(s.display())
        click(s, cell_of(s, "f = file by file"))
        assert screen_holds(s, lambda t: "y = keep" in t, ANSWER_S), "\n".join(s.display())
        quiet(s)
        if (work / name).read_text() == T_NEW and "u.c ?" in "\n".join(s.display()):
            s.key("y")
            quiet(s)
        s.display()
        shown = answers_drawn(s, _read(_trace_path(work)))
        assert (shown["y"][0], shown["n"][0]) == ("y = keep", "n = revert"), str(shown) + "\n".join(s.display())
        click(s, shown["n"][1])
        assert wait_until(s, lambda: (work / name).read_text() == T_ORIG, ANSWER_S, what="the file"), \
            "\n".join(s.display())


# @scenario SC-ai-pane-aim-09
@pytest.mark.parametrize("cols", [40, UNCUT_COLS])
def test_r_and_the_way_back_are_clicked(tmp_path, cols):
    work, session = review(tmp_path, cols)
    with session as s:
        open_review(s, work)
        click(s, cell_of(s, "r = REVERT all"))
        assert wait_trace(s, _trace_path(work), "changeset revert all", ANSWER_S), _read(_trace_path(work))[-800:]
        assert wait_until(s, lambda: (work / "t.c").read_text() == T_ORIG, ANSWER_S, what="the old text")
        s.open_question_by_key()
        assert screen_holds(s, lambda t: "r = bring" in t, ANSWER_S), "\n".join(s.display())
        quiet(s)
        click(s, cell_of(s, "r = bring"))
        assert wait_until(s, lambda: (work / "t.c").read_text() == T_NEW, ANSWER_S, what="the run's text")


# @scenario SC-ai-pane-aim-11
@pytest.mark.parametrize("words,runs", [("y = allow", True), ("n / Esc", False)], ids=["y", "n"])
def test_a_command_asked_about_in_the_pane_is_answered_by_a_click(tmp_path, words, runs):
    r = Run(tmp_path, "run", cols=UNCUT_COLS)
    with r.s as s:
        web_asked(r)
        assert cell_of(s, words), r.scr()
        click(s, cell_of(s, words))
        assert wait_until(s, lambda: r.answered() if runs else "denied" in r.scr(), 20, what="the answer"), r.scr()
        assert (r.ws / "ONE").exists() == runs


# @scenario SC-ai-pane-aim-12
def test_the_next_of_a_file_that_stays_is_clicked(tmp_path):
    work, session = review(tmp_path, UNCUT_COLS)
    with session as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("change two files")
        s.key("\r", delay=1.0)
        assert wait_trace(s, _trace_path(work), "question waits", 30), _read(_trace_path(work))[-800:]
        (work / "u.c").write_text("int his(void){return 1;}\n")
        open_the_waiting_question(s, 30)
        assert screen_holds(s, lambda t: "f = file by file" in t, ANSWER_S), "\n".join(s.display())
        quiet(s)
        click(s, cell_of(s, "f = file by file"))
        for _ in range(2):
            quiet(s)
            if cell_of(s, "Enter = next"):
                break
            s.key("y")
        assert cell_of(s, "Enter = next"), "\n".join(s.display())
        before = _read(_trace_path(work)).count(CLICKED)
        click(s, cell_of(s, "Enter = next"))
        assert wait_until(s, lambda: _read(_trace_path(work)).count(CLICKED) > before, ANSWER_S, what="the click")
        assert screen_holds(s, lambda t: "review done" in t or "keep t.c" in t, ANSWER_S), "\n".join(s.display())


# @scenario SC-ai-pane-aim-13
def test_the_commit_of_a_review_is_clicked(tmp_path):
    work, session = review(tmp_path, UNCUT_COLS, with_git=True)
    with session as s:
        open_review(s, work)
        click(s, cell_of(s, "c = commit"))
        assert screen_holds(s, lambda t: "ommit message" in t, ANSWER_S), "\n".join(s.display())


# @scenario SC-ai-pane-aim-10
def test_a_key_or_a_new_question_under_the_held_button_answers_nothing(tmp_path):
    work, session = review(tmp_path, UNCUT_COLS)
    with session as s:
        open_review(s, work)
        at = cell_of(s, "r = REVERT all")
        press(s, at)
        s.key_at_his_pace("f")                            # the files are asked about while the button is down
        release(s, at, RACE_PACE_S)
        assert "changeset revert all" not in _read(_trace_path(work))
        assert (work / "t.c").read_text() == T_NEW
