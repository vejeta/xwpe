"""What he types in his file while a question of the assistant opens is in his file, every letter of it.

A chat asks for web access while he writes.  The question waits for him: no letter answers it,
and none is lost.  They stand in his file, in their order, when the question has been answered,
whatever the moment it opened at, and whichever way he answered.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_typed_text.py
"""
import os

import pytest
from build_config import requires
from test_ai_box_clicks import cell_of, click
from test_ai_box_clicks_aim import ARMED
from test_ai_pane_clicks import ANSWER_S, quiet
from test_ai_pane_clicks_aim import UNCUT_COLS, WEB_ON
from test_ai_question_line_back import HIS_FILE, UNARMED
from test_ai_second_kinds import Run, SEED
from wpe_driver import ALT, REVIEW_ROW, WAITING_REVIEW, wait_until

pytestmark = requires("enable-ai")

HIS_WORDS = "yes any words "
PACE_S = 0.15
MOMENTS = 10                       # the question opens before, between and behind his letters
STEP_S = 0.1
BACKSPACE, LINE_BEGIN, ESC = "\x7f", "\x1b[H", "\x1b"
NEXT_ASKED = "approve question open"
PASTE = "\x1b[200~%s\x1b[201~"
NOT_ON = "chat web access not enabled"
QUESTION_S = 40


def his_file(s):
    """The rows of his file that hold what was there, as the screen shows them."""
    return [r for r in s.display() if SEED.strip() in r]


def asked_while_he_types(r, words, before=0.0):
    """He asks in the chat, goes to his file, waits @before seconds and types; then the question stands."""
    r.s.goes_to_questions = False
    r.ask()
    r.s.key_at_his_pace(HIS_FILE, pace=PACE_S)
    r.s.pause_at_his_pace(before)
    r.s.key_at_his_pace(*words, pace=PACE_S)
    assert wait_until(r.s, lambda: UNARMED in r.ai() and cell_of(r.s, "y = enable"), QUESTION_S,
                      what="the question"), r.scr()
    quiet(r.s)
    assert ARMED not in r.ai() and WEB_ON not in r.ai() and NOT_ON not in r.ai(), r.ai()[-600:]


def words_are_whole(r, words):
    assert wait_until(r.s, lambda: any(words + SEED.strip() in row for row in his_file(r.s)), ANSWER_S,
                      what="his words"), r.scr() + r.ai()[-600:]


# @scenario SC-ai-question-typed-01
@pytest.mark.parametrize("moment", range(MOMENTS))
def test_letters_typed_while_the_question_opens_are_in_his_file(tmp_path, moment):
    """He answers, also the question that comes right after: his letters do not put that one to sleep, and they are
    whole in his file whenever the first one opened."""
    r = Run(tmp_path, "web", cols=UNCUT_COLS)
    with r.s as s:
        asked_while_he_types(r, HIS_WORDS, moment * STEP_S)
        click(s, cell_of(s, "y = enable"))
        assert wait_until(s, lambda: ARMED in r.ai(), ANSWER_S, what="the way to it"), r.scr() + r.ai()[-600:]
        quiet(s)
        s.key("y")
        assert wait_until(s, lambda: WEB_ON in r.ai(), ANSWER_S, what="the y"), r.scr() + r.ai()[-600:]
        assert wait_until(s, lambda: NEXT_ASKED in r.ai(), ANSWER_S, what="the next question"), r.ai()[-600:]
        quiet(s)
        assert r.ai().count(UNARMED) == 1, r.ai()[-600:]
        s.key(ESC)
        words_are_whole(r, HIS_WORDS)


# @scenario SC-ai-question-typed-02
def test_letters_typed_while_the_question_opens_outlive_its_refusal(tmp_path):
    """Esc from his file refuses, and his letters are there."""
    r = Run(tmp_path, "web", cols=UNCUT_COLS)
    with r.s as s:
        asked_while_he_types(r, HIS_WORDS)
        s.key(ESC)
        assert wait_until(s, lambda: NOT_ON in r.ai(), ANSWER_S, what="the refusal"), r.scr() + r.ai()[-600:]
        words_are_whole(r, HIS_WORDS)


# @scenario SC-ai-question-typed-03
def test_keys_that_write_and_move_are_kept_in_their_order(tmp_path):
    """Backspace and an arrow among the letters do in his file what they did in his head."""
    r = Run(tmp_path, "web", cols=UNCUT_COLS)
    with r.s as s:
        asked_while_he_types(r, "", 0.0)
        s.key_at_his_pace(*"twx", BACKSPACE, "o", " ", LINE_BEGIN, *"one ", pace=PACE_S)
        s.key(ESC)
        assert wait_until(s, lambda: NOT_ON in r.ai(), ANSWER_S, what="the refusal"), r.scr() + r.ai()[-600:]
        words_are_whole(r, "one two ")


# @scenario SC-ai-question-typed-04
def test_a_paste_into_his_file_while_a_question_waits_is_kept_whole(tmp_path):
    """A pasted text with a y and an n in it answers nothing and is in his file."""
    r = Run(tmp_path, "web", cols=UNCUT_COLS)
    with r.s as s:
        asked_while_he_types(r, "a")
        s.key(PASTE % "yn pasted ")
        quiet(s)
        assert WEB_ON not in r.ai() and NOT_ON not in r.ai(), r.ai()[-600:]
        s.key(ESC)
        assert wait_until(s, lambda: NOT_ON in r.ai(), ANSWER_S, what="the refusal"), r.scr() + r.ai()[-600:]
        words_are_whole(r, "ayn pasted ")


# @scenario SC-ai-question-typed-05
def test_a_paste_behind_letters_typed_under_the_question_is_still_a_paste(tmp_path):
    """The pasted line stands as it was copied: it is not indented as a typed one would be.  His next letters are typed
    again."""
    r = Run(tmp_path, "web", cols=UNCUT_COLS)
    with r.s as s:
        asked_while_he_types(r, "")
        s.key_at_his_pace(*"   in", pace=PACE_S)
        s.key(PASTE % "\rout ")
        s.key_at_his_pace(*"by", pace=PACE_S)
        s.key(ESC)
        assert wait_until(s, lambda: NOT_ON in r.ai(), ANSWER_S, what="the refusal"), r.scr() + r.ai()[-600:]
        words_are_whole(r, "out by")
        assert any(row[1:].startswith("out by" + SEED.strip()) for row in his_file(s)), r.scr()


def nothing_answered(r):
    assert WEB_ON not in r.ai() and NOT_ON not in r.ai() and ARMED not in r.ai(), r.ai()[-600:]


# @scenario SC-ai-question-typed-06
def test_he_sees_each_letter_while_the_question_waits(tmp_path):
    """The question stands unanswered and his file shows what he types: letters, a Backspace, an arrow, Enter and a
    paste.  Ctrl-U takes the paste back in one step when the question is over."""
    r = Run(tmp_path, "web", cols=UNCUT_COLS)
    with r.s as s:
        asked_while_he_types(r, "ab")
        words_are_whole(r, "ab")
        for key, words in (("c", "abc"), ("y", "abcy"), (BACKSPACE, "abc"), (" ", "abc "), ("n", "abc n")):
            s.key(key)
            words_are_whole(r, words)
        s.key(PASTE % "yn pasted ")
        words_are_whole(r, "abc nyn pasted ")
        s.key(LINE_BEGIN)
        s.key("0")
        words_are_whole(r, "0abc nyn pasted ")
        s.key("\r")
        assert wait_until(s, lambda: any("abc nyn pasted " in row and "0abc" not in row for row in his_file(s)),
                          ANSWER_S, what="the new line"), r.scr()
        nothing_answered(r)
        assert "kept for your file" not in r.scr(), r.scr()
        s.key(ESC)
        assert wait_until(s, lambda: NOT_ON in r.ai(), ANSWER_S, what="the refusal"), r.scr() + r.ai()[-600:]
        assert any("abc nyn pasted " + SEED.strip() in row for row in his_file(s)), r.scr()


# @scenario SC-ai-question-typed-07
def test_a_paste_under_a_question_is_one_step_of_undo(tmp_path):
    """The question is refused, and one Ctrl-U takes the paste out and leaves the letter before it."""
    r = Run(tmp_path, "web", cols=UNCUT_COLS)
    with r.s as s:
        asked_while_he_types(r, "a")
        s.key(PASTE % "yn pasted ")
        words_are_whole(r, "ayn pasted ")
        s.key(ESC)
        assert wait_until(s, lambda: NOT_ON in r.ai(), ANSWER_S, what="the refusal"), r.scr() + r.ai()[-600:]
        s.key("\x15")
        words_are_whole(r, "a")
        assert not any("pasted" in row for row in his_file(s)), r.scr()


OVER_HIS_FILE = "TOOL write_file t.c\nnew " + SEED + "@@END@@TURN@@DONE ok"


# @scenario SC-ai-question-typed-08
@pytest.mark.parametrize("answer", ["y", "n"])
def test_letters_for_the_file_a_yes_would_write_are_counted_beside_it(tmp_path, answer):
    """The assistant asks to write the file he is in (it has a second name).  A yes gives it a new text, so his
    letters wait: the box says how many, and they stand before the word he was at when he has answered, either way."""
    r = Run(tmp_path, "review", cols=UNCUT_COLS, more_env={"XWPE_AI_MOCK_REPLY": OVER_HIS_FILE})
    os.link(r.ws / "t.c", r.ws / "second-name.c")
    with r.s as s:
        s.goes_to_questions = False
        r.ask()
        s.key_at_his_pace(HIS_FILE, pace=PACE_S)
        assert wait_until(s, lambda: "Write t.c ?" in r.scr(), QUESTION_S, what="the box"), r.scr() + r.ai()[-900:]
        quiet(s)
        assert UNARMED in r.ai(), r.ai()[-600:]
        s.key_at_his_pace(*"abc", pace=PACE_S)
        assert wait_until(s, lambda: "Letters kept for your file: 3" in r.scr(), ANSWER_S,
                          what="the count"), r.scr() + r.ai()[-600:]
        assert not any("abc" in row for row in his_file(s)), r.scr()
        s.key(ALT.AI)
        s.key("o")
        quiet(s)
        s.key(answer)
        new = "new " if answer == "y" else ""
        assert wait_until(s, lambda: any(new + "abc" + SEED.strip() in row for row in his_file(s)), ANSWER_S,
                          what="his letters"), r.scr() + r.ai()[-600:]
        assert "kept for your file" not in r.scr(), r.scr()


def test_letters_kept_beside_an_open_review_name_it_as_a_review(tmp_path):
    """The run is over and he opened its review, then clicked back into the file a revert would write: the row
    says how many letters wait, and that it is the review that waits, not a question of the assistant."""
    r = Run(tmp_path, "review", cols=UNCUT_COLS, more_env={"XWPE_AI_MOCK_REPLY": OVER_HIS_FILE})
    with r.s as s:
        s.goes_to_questions = False
        r.ask()
        s.key_at_his_pace(HIS_FILE, pace=PACE_S)
        assert wait_until(s, lambda: WAITING_REVIEW in r.scr(), QUESTION_S, what="the review to wait"), r.scr()
        s.key(ALT.AI)
        s.key("o")
        assert wait_until(s, lambda: "keep all" in r.scr(), ANSWER_S, what="the review"), r.scr() + r.ai()[-900:]
        quiet(s)
        at = cell_of(s, SEED.strip())
        assert at, r.scr()
        click(s, at)
        s.key_at_his_pace(*"abc", pace=PACE_S)
        kept = "Letters kept for your file: 3.  " + REVIEW_ROW + "Alt-A O to open it"
        assert wait_until(s, lambda: kept in r.scr(), ANSWER_S, what="the count"), r.scr() + r.ai()[-600:]
