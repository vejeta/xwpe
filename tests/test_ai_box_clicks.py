"""A click on an answer in the key row of one of the assistant's boxes is that answer.

The boxes (a write, an edit, a plan, a command, a read outside the folder, the change
of the user's hooks) name their answers in the bottom border: "y allow  n / Esc deny".
The table clicks every one of them.  The rows below it hold the guards: a click is judged
as its key is, so it says yes only after the question's second and after the last page,
once for a held or a repeated button, and never where another answer has come under a
resting pointer.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_box_clicks.py
"""
import re

import pytest
from host_tools import needs
from build_config import requires
from gui_owner import QUESTION_QUIET as QUIET, box_settled, wait_scale
from test_ai_changeset import _trace_text
from test_ai_contain_d185_commit import RUN_EDIT, _press_c, _session
from test_ai_contain_round13 import _hooks
from test_ai_second_kinds import KINDS, NEW, PGDN, Run, SETTLED
from wpe_driver import wait_box_keys, wait_until

pytestmark = requires("enable-ai")

PRESS = "\033[<0;%d;%dM"
RELEASE = "\033[<0;%d;%dm"
ESC, ENTER = 27, 13
NARROW = 40
CLICK_PACE_S = 0.15
RACE_PACE_S = 0.3
HELD_S = 0.8
SECOND_TICKS = 20                 # of a tenth of a second each: the silence asked for by the row about it

# kind of box: the answers its row names, and the code each one ends the box with
ANSWERS = {
    "write": {"y allow": ord("Y"), "n /": ord("N"), "Esc deny": ESC},
    "edit": {"y apply": ord("Y"), "n skip": ord("N"), "a all": ord("A"), "q stop": ord("Q"), "Esc drop": ESC},
    "plan": {"Enter": ENTER, "A = Apply all": ord("A"), "F = Review": ord("F"), "Q/": ord("Q"), "Esc = Cancel": ESC},
    "read": {"y once": ord("Y"), "n /": ord("N"), "Esc no": ESC},
}
TABLE = [(kind, words) for kind in sorted(ANSWERS) for words in ANSWERS[kind]]


def places(trace):
    """{key: (x, y, w)} of the key row drawn last, as the editor's trace has it."""
    drawn = re.findall(r"box \S+ places row=(\d+)(.*)", trace)
    if not drawn:
        return {}
    row, keys = drawn[-1]
    return {k: (int(x), int(row), int(w)) for k, x, w in re.findall(r"(\S+)@(\d+)\+(\d+)", keys)}


def cell_of(s, words):
    """The cell of the first letter of @words in the lowest row that shows them, or None."""
    rows = s.display()
    for y in range(len(rows) - 1, -1, -1):
        if words in rows[y]:
            return rows[y].index(words), y
    return None


def press(s, at, pace=CLICK_PACE_S):
    s.key_at_his_pace(PRESS % (at[0] + 1, at[1] + 1), pace=pace)


def release(s, at, pace=CLICK_PACE_S):
    s.key_at_his_pace(RELEASE % (at[0] + 1, at[1] + 1), pace=pace)


def click(s, at, pace=CLICK_PACE_S):
    press(s, at)
    release(s, at, pace)


def answered(r):
    """The codes the boxes ended with, in their order."""
    return [int(n) for n in re.findall(r"box \S+ answer=(-?\d+)", r.ai())]


def opened(r):
    r.ask()
    assert wait_until(r.s, lambda: SETTLED in r.ai(), 40, what="the question"), r.ai()[-600:]


def quiet_since(r, words):
    assert wait_until(r.s, lambda: QUIET in r.ai()[r.ai().rfind(words):], 20, what="the second"), r.ai()[-600:]


# @scenario SC-ai-box-click-01
@pytest.mark.parametrize("kind,words", TABLE, ids=["%s-%s" % (k, w.split()[0].strip("/")) for k, w in TABLE])
def test_a_click_on_an_answer_is_its_key(tmp_path, kind, words):
    r = Run(tmp_path, kind, cols=100)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)
        if words == "Enter":                       # a question that came by itself takes no Enter before he has moved
            s.key_at_his_pace("\033[A", pace=0.3)
            quiet_since(r, "place")
        at = cell_of(s, words)
        assert at, "the row does not name %r:\n%s" % (words, r.scr())
        click(s, at)
        assert wait_until(s, lambda: answered(r), 10, what="the answer"), r.scr() + r.ai()[-600:]
        assert answered(r)[0] == ANSWERS[kind][words], r.ai()[-600:]


# @scenario SC-ai-box-click-02
def test_a_click_in_the_second_answers_nothing_and_the_same_place_answers_after_it(tmp_path):
    """The words stay under his pointer when the row says "again", so he clicks where he clicked.  The second
    is as long as the row needs to find the words and click them on this machine."""
    r = Run(tmp_path, "write", cols=100,
            more_env={"XWPE_TEST_SEAMS": "1", "XWPE_TEST_FAULT": "ai-answer-quiet:%d" % int(1 + SECOND_TICKS * wait_scale())})
    with r.s as s:
        opened(r)
        at = cell_of(s, "y allow")
        click(s, at)
        assert wait_until(s, lambda: "Press y again in a second" in r.scr(), 10, what="the note"), r.scr()
        assert cell_of(s, "y allow") == at, "the answer moved away from his pointer:\n" + r.scr()
        assert not answered(r), r.ai()[-600:]
        quiet_since(r, "question ignored")
        click(s, at)
        assert wait_until(s, lambda: answered(r) == [ord("Y")], 10, what="the answer"), r.ai()[-600:]


# @scenario SC-ai-box-click-03
def test_a_click_beside_the_words_and_one_let_go_elsewhere_do_nothing(tmp_path):
    r = Run(tmp_path, "write", cols=100)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)
        yes, no = cell_of(s, "y allow"), cell_of(s, "n /")
        click(s, (no[0] - 1, no[1]))               # between two answers
        click(s, (yes[0] - 1, yes[1]))             # before the first
        click(s, (yes[0], yes[1] - 1))             # the row above it
        s.pause_at_his_pace(RACE_PACE_S)
        press(s, yes)
        release(s, (yes[0], yes[1] - 2))           # he thought better of it
        assert not answered(r), r.ai()[-600:]
        assert cell_of(s, "y allow") == yes, r.scr()


# @scenario SC-ai-box-click-04
def test_a_held_button_and_a_double_click_answer_once(tmp_path, monkeypatch):
    """One press held down says one yes; a double click on the first of two boxes leaves the second open."""
    monkeypatch.setitem(KINDS, "edit", (NEW.replace("a = 1;", "a = 11;"), "e", "y"))
    r = Run(tmp_path, "edit", cols=100)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)
        at = cell_of(s, "y apply")
        press(s, at, pace=HELD_S)
        assert not answered(r), "the press answered before it was let go"
        release(s, at)
        click(s, at)
        click(s, at)
        assert wait_until(s, lambda: r.ai().count("box diff-box open") == 2, 10, what="the second box"), r.ai()[-900:]
        s.pause_at_his_pace(HELD_S)
        assert answered(r) == [ord("Y")], r.ai()[-900:]


# @scenario SC-ai-box-click-05
def test_a_long_box_is_read_with_clicks_and_the_yes_waits_for_its_last_page(tmp_path):
    """PgDn is a place too.  He clicks on it to the end; the answers that take its place under his
    pointer are not taken for one click more, and before the end no yes is offered to click."""
    r = Run(tmp_path, "longwrite", cols=100)
    with r.s as s:
        opened(r)
        assert "y" not in places(r.ai()) and cell_of(s, "y allow") is None, r.scr()
        at = cell_of(s, "PgDn")

        def one_more():
            if "question last page shown" not in r.ai():
                click(s, at, pace=RACE_PACE_S)
            return "question last page shown" in r.ai()

        assert wait_until(s, one_more, 40, what="the last page"), r.scr()
        for _ in range(4):
            click(s, at, pace=RACE_PACE_S)
        assert not answered(r), "a click meant for PgDn answered:\n" + r.scr() + r.ai()[-900:]

        # Esc has come under his pointer: the row says so, and after a second it is an answer like any other
        assert "Press Esc again in a second" in r.scr(), r.scr()
        quiet_since(r, "question answer clicked")
        click(s, at)
        assert wait_until(s, lambda: answered(r) == [ESC], 10, what="the answer"), r.ai()[-600:]


# @scenario SC-ai-box-click-06
def test_a_click_made_before_the_box_was_there_says_nothing(tmp_path):
    """The button goes down where the answer will be, the box comes, and he lets go: no answer."""
    for run in ("look", "click"):
        (tmp_path / run).mkdir()
    r = Run(tmp_path / "look", "write", cols=100)
    with r.s as s:
        opened(r)
        at = cell_of(s, "y allow")
    r = Run(tmp_path / "click", "write", cols=100)
    with r.s as s:
        r.ask()
        press(s, at)
        assert SETTLED not in r.ai(), "the press came too late to say anything"
        s._drain(1.0)
        release(s, at)
        assert wait_until(s, lambda: SETTLED in r.ai(), 40, what="the box"), r.ai()[-600:]
        quiet_since(r, SETTLED)
        assert cell_of(s, "y allow") == at, r.scr()
        assert not answered(r), r.ai()[-900:]


# @scenario SC-ai-box-click-07
@pytest.mark.parametrize("kind", sorted(ANSWERS))
def test_a_box_of_40_columns_has_a_place_for_each_answer_it_shows(tmp_path, kind):
    """Words that fall away take their place with them; the note that stands for the keys is the key it names."""
    r = Run(tmp_path, kind, cols=NARROW)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)

        def read_on():
            if "not shown" in r.scr():
                s.key_at_his_pace(PGDN, pace=RACE_PACE_S)
            return "not shown" not in r.scr()

        assert wait_until(s, read_on, 20, what="the last page"), r.scr()
        rows = s.display()
        shown = places(r.ai())
        assert shown, r.scr()
        for key, (x, y, w) in shown.items():
            words = rows[y][x:x + w]
            assert words.lower().startswith(key.lower()), (key, words, rows[y])
            assert 0 < x and x + w < NARROW, rows[y]
        first = next(k for k in shown if k in ("y", "a", "A"))        # as the row writes it
        x, y, _ = shown[first]
        s.key_at_his_pace("\x07", pace=CLICK_PACE_S)       # a key it does not know: its second begins again
        click(s, (x, y))
        assert wait_until(s, lambda: "Press %s again" % first in r.scr(), 10, what="the note"), r.scr()
        assert not answered(r)
        quiet_since(r, "question ignored")
        x, y, _ = places(r.ai())[first]
        click(s, (x, y))
        assert wait_until(s, lambda: answered(r), 10, what="the answer"), r.scr() + r.ai()[-600:]
        assert answered(r)[0] == ord(first.upper())


# @scenario SC-ai-box-click-08
@needs("git", "fact:namespaces")
def test_the_answers_about_his_hooks_change_are_clicked(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"})

    def steps(s, trace):
        _press_c(s)
        wait_box_keys(s, trace, box_settled("review-hook-apply"), 60)
        assert wait_until(s, lambda: "Esc" in places(_trace_text(trace)), 10, what="its places")
        at = cell_of(s, "a all")
        assert at, "\n".join(s.display())
        click(s, at)
        assert wait_until(s, lambda: "box review-hook-apply answer=65" in _trace_text(trace), 20,
                          what="the answer"), _trace_text(trace)[-600:]

    _session(tmp_path, ws, RUN_EDIT, steps)


# @scenario SC-ai-box-click-09
def test_an_answer_looks_like_a_button_with_its_key_marked(tmp_path):
    """The words have the colour of a dialog's button, the key another, the cells between them the frame's."""
    r = Run(tmp_path, "write", cols=100)
    with r.s as s:
        opened(r)
        x, y = cell_of(s, "y allow")
        cells = s.screen.buffer[y]
        key, word, gap = cells[x], cells[x + 2], cells[x + len("y allow")]
        assert word.bg != gap.bg and key.bg == word.bg, (key, word, gap)
        assert (key.fg, key.bold) != (word.fg, word.bold), (key, word)
