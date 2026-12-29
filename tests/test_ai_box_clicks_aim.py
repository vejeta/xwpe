"""No answer of the assistant's boxes is given by a click that was not aimed at it.

Each row makes a yes likely by accident and asks that none is said: a drag that ends on
the answer, a box that moves between press and release, clicks made in a series over
several boxes, the wheel and the other buttons.  Then the boxes and widths that
tests/test_ai_box_clicks.py leaves out: whatever such a box draws in its key row can be
clicked, and nothing else in that row can.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_box_clicks_aim.py
"""
import re

import pytest
from build_config import requires
from test_ai_box_clicks import (CLICK_PACE_S, HELD_S, RACE_PACE_S, answered, cell_of, click, opened, places, press,
                                quiet_since, release)
from test_ai_second_kinds import KINDS, PGDN, Run, SETTLED
from wpe_driver import wait_until

pytestmark = requires("enable-ai")

REPORT = "\033[<%d;%d;%d%s"
LEFT, MIDDLE, RIGHT, MOTION, WHEEL_UP, WHEEL_DOWN = 0, 1, 2, 32, 64, 65
YES = ord("Y")
ARMED = "question armed"
SERIES_CLICKS = 14
LONG_COMMAND = "true " + " ".join("word%03d" % i for i in range(400))
WRITES = "@@TURN@@".join("TOOL write_file %s\nhello\n@@END" % n for n in ("ONE", "TWO", "THREE"))


def report(s, code, at, final="M", pace=CLICK_PACE_S):
    s.key_at_his_pace(REPORT % (code, at[0] + 1, at[1] + 1, final), pace=pace)


def quiet_box(tmp_path, kind="write", cols=100):
    """A session whose first box is open; the caller enters it."""
    return Run(tmp_path, kind, cols=cols)


# @scenario SC-ai-box-aim-01
@pytest.mark.parametrize("start", ["body", "desk", "row", "no"])
def test_a_drag_that_ends_on_the_yes_says_nothing(tmp_path, start):
    r = quiet_box(tmp_path)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)
        yes, no = cell_of(s, "y allow"), cell_of(s, "n /")
        begin = {"body": (yes[0], yes[1] - 1), "desk": (1, yes[1] + 1), "row": (no[0] - 1, no[1]), "no": no}[start]
        report(s, LEFT, begin)
        for x in (yes[0] + 3, yes[0] + 2, yes[0] + 1):
            report(s, MOTION, (x, yes[1]))
        report(s, LEFT, (yes[0] + 1, yes[1]), "m", RACE_PACE_S)
        s.pause_at_his_pace(HELD_S)
        assert not answered(r), "a drag from the %s answered:\n%s" % (start, r.ai()[-600:])
        click(s, yes)                              # and the click he aims there is still the y
        assert wait_until(s, lambda: answered(r) == [YES], 10, what="the answer"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-box-aim-02
def test_a_drag_begun_before_the_box_and_ended_on_its_yes_says_nothing(tmp_path):
    for run in ("look", "drag"):
        (tmp_path / run).mkdir()
    r = quiet_box(tmp_path / "look")
    with r.s as s:
        opened(r)
        yes = cell_of(s, "y allow")
    r = quiet_box(tmp_path / "drag")
    with r.s as s:
        r.ask()
        report(s, LEFT, (yes[0], yes[1] - 2))
        assert SETTLED not in r.ai(), "the press came too late to say anything"
        s._drain(1.0)
        for x in (yes[0] + 3, yes[0] + 2, yes[0] + 1):
            report(s, MOTION, (x, yes[1]))
        report(s, LEFT, (yes[0] + 1, yes[1]), "m")
        assert wait_until(s, lambda: SETTLED in r.ai(), 40, what="the box"), r.ai()[-600:]
        s.pause_at_his_pace(HELD_S)
        assert not answered(r), r.ai()[-600:]


# @scenario SC-ai-box-aim-03
@pytest.mark.parametrize("code", [MIDDLE, RIGHT, WHEEL_UP, WHEEL_DOWN], ids=["middle", "right", "wheel-up", "wheel-down"])
def test_the_wheel_and_the_other_buttons_answer_nothing(tmp_path, code):
    r = quiet_box(tmp_path)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)
        yes, no = cell_of(s, "y allow"), cell_of(s, "n /")
        for at in (yes, no):
            for _ in range(2):
                report(s, code, at)
                if code < WHEEL_UP:
                    report(s, code, at, "m")
        s.pause_at_his_pace(HELD_S)
        assert not answered(r), r.ai()[-600:]
        assert cell_of(s, "y allow") == yes, r.scr()


# @scenario SC-ai-box-aim-04
def test_a_series_of_clicks_allows_one_of_three_writes(tmp_path, monkeypatch):
    """He goes on clicking where the first box was: the next box comes when his hand rests, and takes its own click."""
    monkeypatch.setitem(KINDS, "write", (WRITES + "@@TURN@@DONE ok", "g", "y"))
    r = quiet_box(tmp_path)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)
        yes = cell_of(s, "y allow")
        for _ in range(SERIES_CLICKS):
            click(s, yes)
        assert answered(r) == [YES], r.ai()[-900:]          # box two waits until his hand rests
        assert wait_until(s, lambda: r.ai().count("question settled") == 2, 20, what="the second box"), r.ai()[-900:]
        quiet_since(r, SETTLED)
        assert answered(r) == [YES], r.ai()[-900:]
        click(s, yes)
        assert wait_until(s, lambda: answered(r) == [YES, YES], 10, what="the second yes"), r.ai()[-900:]


# @scenario SC-ai-box-aim-05
def test_a_press_on_the_first_box_let_go_on_the_second_says_nothing_to_it(tmp_path, monkeypatch):
    """The y of the keyboard answers box one while the button is down on its yes; box two comes under it."""
    monkeypatch.setitem(KINDS, "write", (WRITES + "@@TURN@@DONE ok", "g", "y"))
    r = quiet_box(tmp_path)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)
        yes = cell_of(s, "y allow")
        report(s, LEFT, yes)
        s.key_at_his_pace("y", pace=CLICK_PACE_S)
        assert wait_until(s, lambda: r.ai().count("question settled") == 2, 20, what="the second box"), r.ai()[-900:]
        s._drain(1.5)                              # its second is over with the button down
        for x in (yes[0] + 2, yes[0] + 1):
            report(s, MOTION, (x, yes[1]))
        report(s, LEFT, yes, "m")
        s.pause_at_his_pace(HELD_S)
        assert answered(r) == [YES], r.ai()[-900:]


# @scenario SC-ai-box-aim-06
@pytest.mark.parametrize("cols", [84, 130])
def test_a_box_that_moves_while_the_button_is_down_says_nothing(tmp_path, cols):
    """The new size puts the box elsewhere: a button let go there, on the old yes or the new, is no yes."""
    for run, to_new in (("old", False), ("new", True)):
        (tmp_path / run).mkdir()
        r = quiet_box(tmp_path / run)
        with r.s as s:
            opened(r)
            quiet_since(r, SETTLED)
            yes = cell_of(s, "y allow")
            report(s, LEFT, yes)
            s.resize(cols, 30)
            moved = cell_of(s, "y allow")
            assert moved and moved != yes, r.scr()
            end = moved if to_new else yes
            report(s, MOTION, end)
            report(s, LEFT, end, "m")
            s.pause_at_his_pace(HELD_S)
            assert not answered(r), "%s: %s" % (run, r.ai()[-900:])
            click(s, moved)
            assert wait_until(s, lambda: answered(r) == [YES], 10, what="the answer"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-box-aim-07
def test_a_double_click_on_the_words_that_open_a_sleeping_box_says_no_yes(tmp_path):
    """The letter he typed for something else put the box to sleep.  "Alt-A O to answer" is a place to click;
    the second click of a double click there, on whatever answer has come under it, is not that answer."""
    r = quiet_box(tmp_path)
    with r.s as s:
        opened(r)
        s.key_at_his_pace("x", pace=RACE_PACE_S)
        assert wait_until(s, lambda: cell_of(s, "O to answer"), 10, what="the sleeping row"), r.scr()
        quiet_since(r, "unarmed")
        shown = places(r.ai())
        assert set(shown) == {"opens", "Esc"}, shown
        x, y, w = shown["opens"]
        for dx in (0, 1):
            click(s, (x + w // 2 + dx, y))
        assert ARMED in r.ai() and not answered(r), r.ai()[-600:]
        assert wait_until(s, lambda: cell_of(s, "y allow"), 10, what="the answers"), r.scr()
        quiet_since(r, ARMED)
        click(s, cell_of(s, "y allow"))
        assert wait_until(s, lambda: answered(r) == [YES], 10, what="the answer"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-box-aim-08
@pytest.mark.parametrize("cols", [20, 30, 40, 80, 200])
@pytest.mark.parametrize("kind", ["edit", "plan", "write"])
def test_what_the_row_draws_can_be_clicked_and_no_more(tmp_path, kind, cols):
    """Each cell of the row is one of its answers' or none, and every answer starts with its key as drawn."""
    r = quiet_box(tmp_path, kind, cols)
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)

        def read_on():
            if "question last page shown" not in r.ai() and " not shown" in r.scr():
                s.key_at_his_pace(PGDN, pace=RACE_PACE_S)
            return set("yaA") & set(places(r.ai()))

        assert wait_until(s, read_on, 30, what="a yes in the row"), r.scr()
        shown, taken = places(r.ai()), set()
        y = next(iter(shown.values()))[1]
        row = s.display()[y][:cols]
        for key, (x, _, w) in shown.items():
            if x >= cols:
                continue                           # a box of a very narrow screen runs over its edge
            words = row[x:x + w]
            assert words.lower().startswith(key.lower()), (key, words, row)
            assert not taken & set(range(x, x + w)), row
            taken |= set(range(x, x + w))
        said = row[min(taken) - 1:]                # up to the frame's line, which the driver shows as a q or a j
        said = re.split(r"q{2,}|q?j\b|  Enter after", said)[0]
        drawn = {min(taken) - 1 + i for i, c in enumerate(said) if c.isalnum()}
        assert drawn <= taken, "words nobody can click: %r" % row
        edge = min(taken) - 1
        click(s, (edge, y))
        click(s, (max(taken) + 1, y))
        assert not answered(r), row
        first = next(k for k in shown if k in "yaA")
        x, _, w = shown[first]
        quiet_since(r, SETTLED)
        s._drain(1.5)                              # the last page has a second of its own
        click(s, (x + w - 1, y))                   # the last cell of its words
        assert wait_until(s, lambda: answered(r), 10, what="the answer"), r.scr() + r.ai()[-600:]
        assert answered(r)[0] == ord(first.upper())


# @scenario SC-ai-box-aim-10
@pytest.mark.parametrize("words,code", [("y once", YES), ("f this folder", ord("F")), ("a always", ord("A"))])
def test_the_folder_answers_of_a_read_are_clicked(tmp_path, monkeypatch, words, code):
    folder = tmp_path / "beside"
    folder.mkdir()
    (folder / "a.txt").write_text("SECRET-LINE\n")
    monkeypatch.setitem(KINDS, "read", ("TOOL read_file %s@@TURN@@DONE ok" % (folder / "a.txt"), "g", "y"))
    r = quiet_box(tmp_path, "read")
    with r.s as s:
        opened(r)
        quiet_since(r, SETTLED)
        at = cell_of(s, words)
        assert at, r.scr()
        click(s, (at[0] + len(words) - 1, at[1]))
        assert wait_until(s, lambda: answered(r) == [code], 10, what="the answer"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-box-aim-11
@pytest.mark.parametrize("term", ["vt100", "xterm-mono"])
def test_the_key_is_marked_on_a_screen_without_colours(tmp_path, term):
    r = Run(tmp_path, "write", cols=100, more_env={"TERM": term})
    with r.s as s:
        opened(r)
        x, y = cell_of(s, "y allow")
        key, word = s.screen.buffer[y][x], s.screen.buffer[y][x + 2]
        look = [(c.bold, c.reverse, c.underscore) for c in (key, word)]
        assert key.fg == word.fg == "default", "the row has colours: %r" % (key,)
        assert look[0] != look[1], "the key looks like its words: %r" % (look,)


# @scenario SC-ai-box-aim-09
@pytest.mark.parametrize("words,code", [("y allow", YES), ("n /", ord("N")), ("Esc deny", 27)])
def test_the_box_of_a_long_command_is_clicked_after_its_last_page(tmp_path, monkeypatch, words, code):
    monkeypatch.setitem(KINDS, "run", ("TOOL run_command " + LONG_COMMAND + "@@TURN@@DONE ok", "g", "y"))
    r = quiet_box(tmp_path, "run")
    with r.s as s:
        opened(r)

        def last_page():
            if not cell_of(s, "y allow"):
                s.key_at_his_pace(PGDN, pace=RACE_PACE_S)
            return cell_of(s, "y allow")

        assert wait_until(s, last_page, 30, what="the last page"), r.scr() + r.ai()[-900:]
        s._drain(1.6)
        click(s, cell_of(s, words))
        assert wait_until(s, lambda: "box approve answer=%d" % code in r.ai(), 10, what="the answer"), (
            r.scr() + r.ai()[-600:])
