"""A question of a commit is answered only by a user who has read it and says y or n.

The hooks of this repository run on his own files here, so c in the review asks first.  The question is in the
assistant's box: at 40 columns and 12 rows it is read by paging, a y before its last row does nothing, a click on
an answer is that answer, and neither Enter nor pasted text answers.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_ai_commit_box.py
"""
import pytest

import gui_owner
from build_config import requires
from host_tools import needs
from test_ai_box_clicks import cell_of, click
from test_ai_changeset import _trace_text
from test_ai_contain_d185_commit import RUN_EDIT, _end_of_commit, _press_c, _session
from test_ai_contain_round13 import _hooks
from wpe_driver import box_text, wait_box_keys, wait_until

pytestmark = [requires("enable-ai"), needs("git")]

WHAT = "commit-hooks-on-your-files"
TITLE = "hooks on your files?"
LAST_WORDS = "Commit with them?"
ENTER = "\r"
ESC = "\033"
PAGE_DOWN = "\033[6~"
PASTED_YES = "\033[200~y\r\033[201~"


def at_the_question(tmp_path, monkeypatch, steps, size=None):
    """Press c over a repository whose hooks run on his files, on a screen made @size (columns, rows) first, and
    run @steps(s, answered, ran) at the question once it reads keys.  Return (the trace, whether the hook ran)."""
    monkeypatch.setenv("XWPE_TEST_CONTAIN_FORCE", "none")
    ws = tmp_path / "ws"
    ran = tmp_path / "hook-ran"
    _hooks(ws, {"pre-commit": "#!/bin/sh\ntouch '%s'\n" % ran})

    def walk(s, trace):
        def answered():
            return "box %s answer=" % WHAT in _trace_text(trace)

        if size:
            s.resize(*size)
        _press_c(s)
        wait_box_keys(s, trace, gui_owner.box_settled(WHAT), 60)
        steps(s, answered, ran)
        _end_of_commit(s, trace)
        if size:
            s.resize(160, 40)          # the run's own last look is at the Messages window, whole

    _, trace = _session(tmp_path, ws, RUN_EDIT, walk)
    return trace, ran.exists()


def screen(s):
    return "\n".join(s.display())


def test_at_40_by_12_the_question_is_read_by_paging_and_a_y_before_its_end_does_nothing(tmp_path, monkeypatch):
    def steps(s, answered, ran):
        pages = [box_text(s.display(), TITLE)]
        assert LAST_WORDS not in pages[0], "the question needs no paging here:\n" + screen(s)
        s.key("y", delay=0.8)
        assert not answered() and not ran.exists(), "a y said yes to words he had not seen:\n" + screen(s)
        while LAST_WORDS not in pages[-1]:
            s.key(PAGE_DOWN, delay=0.8)
            pages.append(box_text(s.display(), TITLE))
            assert len(pages) < 8, screen(s)
        read = " ".join(" ".join(pages).replace("\\", "").split())     # without the marks of a wrapped row
        for words in ("This repository's hooks run", "own files, not in a private", "changes in it.", LAST_WORDS):
            assert words in read, "%r was never shown whole: %s" % (words, pages)
        s.key("y", delay=0.8)

    trace, ran = at_the_question(tmp_path, monkeypatch, steps, size=(40, 12))
    assert ran, trace[-600:]


@pytest.mark.parametrize("words,runs", [("y yes", True), ("n no", False)], ids=["y", "n"])
def test_a_click_on_an_answer_of_the_commit_question_is_that_answer(tmp_path, monkeypatch, words, runs):
    def steps(s, answered, ran):
        gui_owner.hold_for(1.2, "the second a new question takes no click in")
        at = cell_of(s, words)
        assert at, "the row does not name %r:\n%s" % (words, screen(s))
        click(s, at)
        assert wait_until(s, answered, 20, what="the answer"), screen(s)

    trace, ran = at_the_question(tmp_path, monkeypatch, steps)
    assert ran is runs, trace[-600:]


@pytest.mark.parametrize("keys", [ENTER, PASTED_YES], ids=["enter", "pasted-y"])
def test_neither_enter_nor_a_pasted_y_answers_the_commit_question(tmp_path, monkeypatch, keys):
    def steps(s, answered, ran):
        s.burst(keys, delay=1.5)
        assert not answered() and not ran.exists(), "%r answered:\n%s" % (keys, screen(s))
        s.key(ESC, delay=0.8)

    trace, ran = at_the_question(tmp_path, monkeypatch, steps)
    assert not ran, trace[-600:]
