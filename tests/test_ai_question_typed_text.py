"""What he types in his file while a question of the assistant opens is in his file, every letter of it.

A chat asks for web access while he writes.  The question waits for him: no letter answers it,
and none is lost.  They stand in his file, in their order, when the question has been answered,
whatever the moment it opened at, and whichever way he answered.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_question_typed_text.py
"""
import pytest
from build_config import requires
from test_ai_box_clicks import cell_of, click
from test_ai_box_clicks_aim import ARMED
from test_ai_pane_clicks import ANSWER_S, quiet
from test_ai_pane_clicks_aim import UNCUT_COLS, WEB_ON
from test_ai_question_line_back import HIS_FILE, UNARMED
from test_ai_second_kinds import Run, SEED
from wpe_driver import wait_until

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
