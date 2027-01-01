"""The assistant writes a file whose window holds words the user has not saved.

The write replaces the window's text, so the user is told: in the box before his yes, and in the pane once it
is done, with how his words come back.  What an earlier write of the run left in the window is not his text
and is never called so.  The words typed here stand in the window only; the file on disk never had them.
"""
import pytest
from build_config import requires
from wpe_driver import (ALT, WpeSession, box_text_if_drawn, pane_logical_lines, pane_says, pane_text_with_history,
                        read_box, wait_review_answerable, wait_until)

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
HIS = "mine "
FIRST = "int main(void){return 1;} /* FIRST */"
SECOND = "int main(void){return 2;} /* SECOND */"
TURNS = "@@TURN@@".join(["TOOL write_file t.c\n%s\n@@END" % FIRST, "TOOL write_file t.c\n%s\n@@END" % SECOND,
                         "DONE both written"])
BOX = "Write t.c ?"
WARNED = "text you have not saved"
TOLD = "the text you had not saved in t.c gave way"
UNDO = "\x15"
WAIT_S = 20


def _started(s):
    s.key(ALT.AI)
    s.key("g")
    s.key("write it twice")
    s.key("\r", delay=0.1)


def _box_with(s, words):
    """The write box that shows @words, whole."""
    assert wait_until(s, lambda: words in box_text_if_drawn(s.display(drain=0), BOX), WAIT_S,
                      what="the box of the write"), "\n".join(s.display())
    return read_box(s, BOX)


def _over(s, path):
    assert wait_until(s, lambda: SECOND in path.read_text() and "both written" in "\n".join(s.display(drain=0)),
                      WAIT_S, what="the end of the run"), "\n".join(s.display())
    return pane_text_with_history(s, ["both written"])


def _undone(s, times):
    """His window after @times of Undo."""
    s.key("\0331", delay=0.5)
    for _ in range(times):
        s.key(UNDO, delay=0.5)
    return "\n".join(s.display())


def _env(tmp_path, dial):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": TURNS,
            "XWPE_AI_POLICY": dial, "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}


# @scenario SC-ai-unsaved-window-box
@pytest.mark.parametrize("typed", [HIS, ""], ids=["his_words", "nothing_typed"])
def test_the_box_says_that_his_unsaved_words_go(tmp_path, typed):
    """Only the first box says it: what the second write replaces is the first one's text."""
    path = tmp_path / "t.c"
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, "ask"), rows=40, cols=100) as s:
        if typed:
            s.key(typed, delay=0.5)
        _started(s)
        first = _box_with(s, "FIRST")
        s.key("y", delay=0.5)
        second = _box_with(s, "SECOND")
        s.key("y", delay=0.5)
        pane = _over(s, path)
        back = _undone(s, 2)
    assert (WARNED in first) == bool(typed), first
    assert WARNED not in second, second
    assert pane_says("\n".join(pane), TOLD) == bool(typed), "\n".join(pane)
    assert typed + SEED.strip() in back, back


# @scenario SC-ai-unsaved-window-dial
def test_at_the_edits_dial_the_pane_says_it_and_undo_brings_the_words_back(tmp_path):
    path = tmp_path / "t.c"
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, "edits"), rows=40, cols=100) as s:
        s.key(HIS, delay=0.5)
        _started(s)
        pane = "\n".join(_over(s, path))
        wait_review_answerable(s, str(tmp_path / "ai.trace"))
        s.key("a", delay=0.8)                          # the review: keep all
        back = _undone(s, 2)
    assert pane_says(pane, TOLD), pane
    assert sum(TOLD in line for line in pane_logical_lines(pane.splitlines())) <= 1, pane
    assert HIS + SEED.strip() in back, back


# @scenario SC-ai-unsaved-window-revert
@pytest.mark.parametrize("typed", [HIS, ""], ids=["his_words", "nothing_typed"])
def test_a_revert_over_words_typed_since_says_it_and_one_undo_brings_them_back(tmp_path, typed):
    """He leaves the review for later, goes on typing in the file, and then reverts."""
    path, trace = tmp_path / "t.c", str(tmp_path / "ai.trace")
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, "edits"), rows=40, cols=100) as s:
        _started(s)
        _over(s, path)
        wait_review_answerable(s, trace)
        s.goes_to_questions = False                    # he goes to his file, and stays there
        s.key("\033", delay=0.8)
        s.key("\0331", delay=0.5)
        if typed:
            s.key(typed, delay=0.5)
        s.goes_to_questions = True
        s.key(ALT.AI)
        s.key("O", delay=0.5)
        wait_review_answerable(s, trace)
        s.key("r", delay=0.5)
        assert wait_until(s, lambda: path.read_text() == SEED, WAIT_S, what="the old file"), "\n".join(s.display())
        pane = "\n".join(pane_text_with_history(s, ["both written"]))
        back = _undone(s, 1)
    assert pane_says(pane, TOLD) == bool(typed), pane
    assert typed + SECOND in back, back
