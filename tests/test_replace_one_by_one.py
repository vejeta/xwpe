"""Replace with OK changes one occurrence and stays there, so the next Replace takes the next one.

It used to look for the hit after it and leave the cursor there, and a second
Replace began behind that hit: every other occurrence was passed over.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_replace_one_by_one.py
"""
import pytest

pytest.importorskip("pyte")

from edit_model.oracle import ENTER, RIGHT, EditSession, alt  # noqa: E402

NEW_TEXT, PROMPT, BACKWARD = alt("n"), alt("p"), alt("b")
QUESTION = "Replace this occurrence"
LINE = "aa aa aa aa"


def _replace_one(s, *options, answer=None):
    """Replace one aa by Z with the OK button; @answer is given to the question when it asks."""
    s.send([alt("s"), "r"] + list("aa") + [NEW_TEXT, "Z"] + list(options) + ([] if answer else [PROMPT]) + [ENTER])
    if answer:
        assert any(QUESTION in row for row in s.last.screen.values()), "Replace did not ask"
        s.send([answer])
    s.send([ENTER])                 # the box that says how many


def _text(s):
    return s.send([RIGHT]).win.disk().decode()


# @scenario SC-edit-model-92
@pytest.mark.parametrize("back,want", [(False, "Z Z aa aa"), (True, "aa aa Z Z")], ids=["forward", "back"])
def test_a_second_replace_takes_the_next_occurrence(tmp_path, back, want):
    with EditSession(str(tmp_path), LINE + "\n") as s:
        s.send([RIGHT] * (len(LINE) if back else 0))
        for _ in range(2):
            _replace_one(s, *([BACKWARD] if back else []), answer="y")
        assert _text(s) == want + "\n"


# @scenario SC-edit-model-92
def test_an_occurrence_answered_no_is_the_only_one_passed_over(tmp_path):
    with EditSession(str(tmp_path), LINE + "\n") as s:
        _replace_one(s, answer="n")
        _replace_one(s, answer="y")
        assert _text(s) == "aa Z aa aa\n"
