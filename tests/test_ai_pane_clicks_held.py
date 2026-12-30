"""What happens while the button is held on an answer written as text.

The button goes down on an answer.  Before it is let go a build prints into Messages, the
question is answered by a key and a newer one takes its place, keys for the window are
pressed, the wheel turns, or the engine writes, asks again or ends.  The editor draws
nothing of what comes from outside while a button is down, so the words under it stay and
the release is their answer, once, and of that question alone.  A key ends the press.

Then what is clicked with another button, in a question that waits for his key, and in a
window that has been made small many times.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_pane_clicks_held.py
"""
import os
import textwrap

import pytest
from build_config import requires
from test_ai_box_clicks import RACE_PACE_S, cell_of, click, press, quiet_since, release
from test_ai_box_clicks_aim import ARMED, MIDDLE, RIGHT, WHEEL_DOWN, WHEEL_UP, report
from test_ai_pane_clicks import (ANSWER_S, MENU, NOT_ENABLED, notice, open_notice, open_review, quiet, review,
                                 screen_holds)
from test_ai_pane_clicks_aim import CLICKED, UNCUT_COLS, WEB_ON, web_asked
from test_ai_question_line_back import HIS_FILE, UNARMED
from test_ai_review_typed import T_ORIG, _read, _trace_path
from test_ai_second_kinds import CMD, KINDS, Run, SETTLED
from wpe_driver import ALT, wait_until

pytestmark = requires("enable-ai")

ALT_K = "\033k"                    # Make: runs the folder's makefile
F1, F5, ALT_F3 = "\033OP", "\033[15~", "\033[13;3~"
OUTSIDE_S = 20                     # for what another program does
# The yes of a command, and of one after the first where no sandbox can close the internet for it.
YES_OF_A_COMMAND = ("y = allow", "y yes")
BUILD_LINES = 40                   # more than Messages shows
GATED_MAKEFILE = ("all:\n\t@cat go\n"          # a fifo: read when the row writes to it
                  "\t@seq -f 'BUILD_LINE %%g' 1 %d\n\t@touch built\n" % BUILD_LINES)
SMALLER = range(44, 23, -1)        # each leaves the places of the answers one row off the window
ENGINE = textwrap.dedent('''\
    import sys, json, os
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    def ask(name, what):
        emit({"type": "control_request", "request_id": name, "request": {
            "subtype": "can_use_tool", "tool_name": name, "input": what}})
    def writes_more():
        for i in range(30):
            emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "MORE %d\\n" % i}]}})
    def asks_a_box():
        ask("Write", {"file_path": os.path.abspath("NEW"), "content": "x\\n"})
    def exits():
        open("did", "w").close()
        os._exit(3)
    log = open("answers.txt", "w")
    sys.stdin.readline()
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    ask("Bash", {"command": "echo hi"})
    open("go").read()
    @DOES@()
    open("did", "w").close()
    for line in sys.stdin:
        log.write("allow\\n" if '"allow"' in line else "deny\\n"); log.flush()
''')


def screen(s):
    return "\n".join(r.rstrip() for r in s.display())


def nothing_said(s):
    """The notice stands and neither of its answers was given."""
    shown = screen(s)
    return MENU not in shown and NOT_ENABLED not in shown and cell_of(s, "y = enable")


# @scenario SC-ai-pane-held-01
def test_a_build_that_prints_under_the_held_button_moves_no_answer(tmp_path):
    """The build's rows are drawn after the release: what he aimed at is what he gets, once."""
    work, session = review(tmp_path, UNCUT_COLS)
    (work / "Makefile").write_text(GATED_MAKEFILE)
    os.mkfifo(str(work / "go"))
    with session as s:
        s.key(ALT_K, delay=1.0)
        open_review(s, work)
        at = cell_of(s, "r = REVERT all")
        assert at, screen(s)
        press(s, at)
        (work / "go").write_text("")
        assert wait_until(s, lambda: (work / "built").exists(), OUTSIDE_S, what="the build"), screen(s)
        s._drain(1.0)
        assert cell_of(s, "r = REVERT all") == at and "BUILD_LINE" not in screen(s), screen(s)
        release(s, at, RACE_PACE_S)
        assert wait_until(s, lambda: (work / "t.c").read_text() == T_ORIG, ANSWER_S, what="the old text"), screen(s)
        assert screen_holds(s, lambda t: "BUILD_LINE" in t, ANSWER_S), screen(s)
        assert _read(_trace_path(work)).count(CLICKED) == 1


# @scenario SC-ai-pane-held-02
@pytest.mark.parametrize("does", ["writes_more", "asks_a_box", "exits"])
def test_what_the_engine_does_under_the_held_button_changes_no_answer(tmp_path, does):
    """More of its words, a second question that opens as a box, its end: one release answers one question."""
    r = Run(tmp_path, "hosted", cols=UNCUT_COLS)
    (r.ws / "engine.py").write_text(ENGINE.replace("@DOES@", does))
    os.mkfifo(str(r.ws / "go"))
    with r.s as s:
        web_asked(r)
        at = cell_of(s, "y = allow")
        assert at, r.scr()
        press(s, at)
        (r.ws / "go").write_text("")
        assert wait_until(s, lambda: (r.ws / "did").exists(), OUTSIDE_S, what="the engine"), r.scr()
        s._drain(1.0)
        assert cell_of(s, "y = allow") == at, r.scr()
        release(s, at, RACE_PACE_S)
        assert wait_until(s, lambda: r.ai().count("host permission tool=Bash allow=1") == 1, ANSWER_S, what="the y"), \
            r.scr() + r.ai()[-600:]
        s._drain(1.0)
        assert s.alive() and r.ai().count(CLICKED) == 1, r.ai()[-900:]
        assert "tool=Write allow" not in r.ai(), r.ai()[-900:]
        if does == "asks_a_box":
            assert cell_of(s, "y allow"), r.scr()         # the second question waits for an answer of its own


# @scenario SC-ai-pane-held-03
@pytest.mark.parametrize("key", ["n", "y"])
def test_a_newer_question_is_not_answered_by_the_older_press(tmp_path, monkeypatch, key):
    """His key answers the first command; the button comes up on the same answer of the second."""
    monkeypatch.setitem(KINDS, "run", (CMD % "ONE" + "@@TURN@@" + CMD % "TWO" + "@@TURN@@DONE ok", "g", "y"))
    r = Run(tmp_path, "run", cols=UNCUT_COLS)
    with r.s as s:
        web_asked(r)
        press(s, cell_of(s, "y = allow"))
        s.key_at_his_pace(key)
        assert wait_until(s, lambda: r.ai().count(SETTLED) > 1, OUTSIDE_S, what="the second question"), r.scr()
        quiet_since(r, SETTLED)
        rows = [(row.index(words), y) for y, row in enumerate(s.display()) for words in YES_OF_A_COMMAND if words in row]
        release(s, rows[-1], RACE_PACE_S)
        s._drain(1.0)
        assert CLICKED not in r.ai() and "arg=touch TWO" in r.ai(), r.ai()[-900:]
        assert (r.ws / "ONE").exists() == (key == "y") and not (r.ws / "TWO").exists()
        click(s, rows[-1])
        assert wait_until(s, lambda: (r.ws / "TWO").exists(), OUTSIDE_S, what="the second command"), r.scr()


# @scenario SC-ai-pane-held-04
@pytest.mark.parametrize("key", [F5, F1, ALT_F3, ALT.FILE], ids=["zoom", "help", "close", "menu"])
def test_a_key_for_the_window_under_the_held_button_ends_the_press(tmp_path, key):
    with notice(tmp_path, UNCUT_COLS) as s:
        open_notice(s)
        press(s, cell_of(s, "y = enable"))
        s.key_at_his_pace(key, pace=0.5)
        s.pause_at_his_pace(0.5)
        assert nothing_said(s), screen(s)
        release(s, cell_of(s, "y = enable"), RACE_PACE_S)
        s.pause_at_his_pace(0.5)
        assert nothing_said(s), screen(s)
        quiet(s)
        click(s, cell_of(s, "y = enable"))
        assert screen_holds(s, lambda t: MENU in t, ANSWER_S), screen(s)


# @scenario SC-ai-pane-held-05
def test_the_wheel_under_the_held_button_moves_no_answer_under_it(tmp_path):
    with notice(tmp_path, UNCUT_COLS) as s:
        open_notice(s)
        at = cell_of(s, "n / Esc")
        press(s, at)
        for wheel in (WHEEL_UP, WHEEL_UP, WHEEL_DOWN):
            report(s, wheel, at)
        under = screen(s).split("\n")[at[1]][at[0]:].startswith("n / Esc")
        release(s, at, RACE_PACE_S)
        s.pause_at_his_pace(0.8)
        assert MENU not in screen(s) and (NOT_ENABLED in screen(s)) == under, screen(s)


# @scenario SC-ai-pane-held-06
@pytest.mark.parametrize("button", [MIDDLE, RIGHT], ids=["middle", "right"])
def test_another_button_on_the_words_answers_nothing(tmp_path, button):
    with notice(tmp_path, UNCUT_COLS) as s:
        open_notice(s)
        for words in ("y = enable", "n / Esc"):
            report(s, button, cell_of(s, words))
            report(s, button, cell_of(s, words), "m", RACE_PACE_S)
            s.pause_at_his_pace(0.5)
            assert nothing_said(s), screen(s)


# @scenario SC-ai-pane-held-07
def test_a_click_on_an_answer_of_a_question_that_waits_only_opens_it(tmp_path):
    """He went on in his file, so the question waits for him.  A click on its "y" is the way to it, not yet the y."""
    r = Run(tmp_path, "web", cols=UNCUT_COLS)
    r.s.goes_to_questions = False                         # the row goes to it, with the button
    with r.s as s:
        r.ask()
        s.key_at_his_pace(HIS_FILE, *"his", pace=0.15)
        assert wait_until(s, lambda: UNARMED in r.ai() and cell_of(s, "y = enable"), 40, what="the question"), r.scr()
        quiet(s)
        assert ARMED not in r.ai(), r.ai()[-600:]
        his = [row.split("(")[0] for row in s.display() if "int main" in row]
        click(s, cell_of(s, "y = enable"))
        assert wait_until(s, lambda: ARMED in r.ai(), ANSWER_S, what="the way to it"), r.scr() + r.ai()[-600:]
        s.pause_at_his_pace(0.8)
        assert CLICKED not in r.ai() and WEB_ON not in r.ai(), r.ai()[-600:]
        assert his == [row.split("(")[0] for row in s.display() if "int main" in row], r.scr()     # his text is as it was
        quiet(s)
        click(s, cell_of(s, "enable web"))                # the cell of the first click would be asked for once more
        assert wait_until(s, lambda: WEB_ON in r.ai(), ANSWER_S, what="the y"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-pane-held-08
def test_the_answers_are_clicked_after_many_new_sizes(tmp_path):
    with notice(tmp_path, UNCUT_COLS) as s:
        open_notice(s)
        for rows in SMALLER:
            s.resize(UNCUT_COLS, rows)
        quiet(s)
        assert cell_of(s, "y = enable"), screen(s)
        click(s, cell_of(s, "y = enable"))
        assert screen_holds(s, lambda t: MENU in t, ANSWER_S), screen(s)
