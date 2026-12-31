"""A key that a line of the bottom row names is clicked as the entries of the bar are.

"The review waits: Alt-A O to open it" was only text: a click on it did nothing.  A click on the key, or on
what the line says it does, is that key now.  A line that names two keys has cells for each; the rest of the
row does nothing, as before; a button let go off the key chooses nothing.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_row_keys.py
"""
import pytest

import gui_owner
from build_config import requires
from host_tools import needs
from test_ai_host_farewell import _end_and_open_the_review, _session, _start
from test_ai_question_row import AWAY_ROW, HERE_ROW, _wait_for_row, _waiting_session
from test_ai_queue import _start_agent
from test_ai_review_list import FEW, MANY, Review, shown
from test_ai_typed_through import FINISHED, SEED, environment, front, status_row
from test_run_end_keyboard import run_ends
from wpe_driver import REVIEW_ROW, OwnWaySession, WpeSession, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(120)]

PRESS, RELEASE = "\033[<0;%d;%dM", "\033[<0;%d;%dm"
ESC = "\033"
WAITS = "question waits for the user"
SETTLED = gui_owner.REVIEW_SETTLED
SIZES = {"wide": (80, 24), "narrow": (40, 12)}
KEEP, REVERT = "changeset keep all", "changeset revert"
READ_S = 1.1
CLICKED = "status row key clicked"
LEFT_FOR_LATER ="for your review: Alt-A O"


def place_of(s, words):
    """The 1-based cell where @words begin on the bottom row."""
    rows = s.display(drain=0.3)
    x = rows[-1].find(words)
    assert x >= 0, "the row does not say %r:\n%s" % (words, "\n".join(rows))
    return x + 1, len(rows)


def click(s, words, into=0, away=0):
    """Press the cell @into cells past the start of @words, and let go @away cells farther.  He has read the line
    first: a click as it comes, or without a second's silence on a key that costs something, is not taken."""
    s._read_for(READ_S, READ_S)
    x, y = place_of(s, words)
    s.key(PRESS % (x + into, y), delay=0.2)
    s.key(RELEASE % (x + into + away, y), delay=0.8)


# @scenario SC-row-keys-01
@needs("git")
@pytest.mark.parametrize("size", SIZES)
@pytest.mark.parametrize("words", ["Alt-A O", "to open it"])
def test_a_click_on_the_key_opens_the_question_that_waits(tmp_path, size, words):
    cols, rows = SIZES[size]
    s, trace = _waiting_session(tmp_path, cols=cols, rows=rows)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: WAITS in trace(), 60, what="the review to wait")
        _wait_for_row(s, HERE_ROW)
        click(s, REVIEW_ROW, into=2)
        assert HERE_ROW in status_row(s) and SETTLED not in trace(), "a click beside the key did something:\n" + shown(s)
        click(s, "Alt-A O", away=-8)
        assert HERE_ROW in status_row(s) and SETTLED not in trace(), "a button let go off the key chose it:\n" + shown(s)
        click(s, words)
        assert wait_until(s, lambda: SETTLED in trace(), 40, what="the review, by the click"), shown(s)
    assert (tmp_path / "t.c").read_text() == SEED, "a press of the key went into his text"


# @scenario SC-row-keys-02
@needs("git")
def test_where_he_has_to_leave_first_the_click_leaves_and_the_next_one_opens(tmp_path):
    s, trace = _waiting_session(tmp_path)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: WAITS in trace(), 60, what="the review to wait")
        _wait_for_row(s, HERE_ROW)
        s.key(ESC + "s", delay=0.9)
        s.key("f", delay=0.9)
        _wait_for_row(s, AWAY_ROW)
        click(s, "Alt-A O")
        _wait_for_row(s, HERE_ROW)
        assert SETTLED not in trace()
        click(s, "Alt-A O")
        assert wait_until(s, lambda: SETTLED in trace(), 40, what="the review"), shown(s)


# @scenario SC-row-keys-03
@needs("git")
@pytest.mark.parametrize("size", SIZES)
@pytest.mark.parametrize("answer", ["keep", "revert", "later"])
def test_each_key_of_the_reviews_line_has_its_cells(tmp_path, size, answer):
    """The review names its keys after one it does not know, and each of them is clicked."""
    words, does = {"keep": (("a = keep all", "a keep"), KEEP), "revert": (("r = REVERT", "r revert"), REVERT),
                   "later": (("Esc = later", "Esc later"), None)}[answer]
    r = Review(tmp_path, FEW, SIZES[size])
    with r.s as s:
        r.opened()
        assert wait_until(s, lambda: gui_owner.QUESTION_QUIET in r.ws.trace(), 40, what="the review's quiet second")
        s.key("z", delay=0.6)
        assert "Esc" in status_row(s), "it did not name its keys:\n" + shown(s)
        click(s, words[size == "narrow"], into=3)
        if does:
            assert wait_until(s, lambda: does in r.ws.trace(), 20, what="the answer"), shown(s)
        else:
            assert wait_until(s, lambda: LEFT_FOR_LATER in status_row(s) or HERE_ROW in status_row(s), 20,
                              what="the review left for later"), shown(s)
            assert not r.answered()


# @scenario SC-row-keys-04
def test_a_click_on_the_key_of_the_end_goes_to_the_pane(tmp_path):
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c") as s:
        _start_agent(s, "TASKONE")
        run_ends(s, trace)
        assert FINISHED in status_row(s), shown(s)
        click(s, "Alt-A A", into=9)
        assert "t.c" not in front(s), "the click did not go to the pane:\n" + shown(s)
        assert FINISHED not in status_row(s), shown(s)


# @scenario SC-row-keys-05
@pytest.mark.parametrize("style,key", [("modern", "Ctrl-S"), ("borland", "F2")])
def test_a_click_on_the_save_key_a_line_names_saves(tmp_path, style, key):
    from test_pipe_window import PIPE_ENV, SAVE_AS_BOX, _changed_and_asked, _screen, _wait_said
    with WpeSession(str(tmp_path), SEED, env_extra=dict(PIPE_ENV, XWPE_KEYS=style), cols=110) as s:
        _changed_and_asked(s, "close")
        s.key("y", delay=1.0)
        _wait_said(s, "save it with %s first" % key)
        click(s, key + " first")
        assert SAVE_AS_BOX in _screen(s), "the click did not save:\n" + _screen(s)


# @scenario SC-row-keys-06
def test_when_the_bar_is_back_its_own_entries_are_clicked(tmp_path):
    """The line is gone: the cells where its key stood are the bar's again."""
    ui = tmp_path / "ui.trace"
    env, trace = environment(tmp_path, "DONE ok", {})
    with OwnWaySession(str(tmp_path), SEED, env_extra=dict(env, XWPE_UI_TRACE=str(ui)), filename="t.c") as s:
        _start_agent(s, "TASKONE")
        run_ends(s, trace)
        x, y = place_of(s, "Alt-A A")
        click(s, "Alt-A A")
        assert CLICKED in ui.read_text(), "the trace does not tell a click on a key"
        s.key(ESC, delay=0.8)
        assert "t.c" in front(s) and FINISHED not in status_row(s), shown(s)
        had = ui.read_text().count(CLICKED)
        s.key(PRESS % (x, y), delay=0.2)
        s.key(RELEASE % (x, y), delay=0.8)
        assert ui.read_text().count(CLICKED) == had, "the line that is gone took the click"


# @scenario SC-row-keys-07
@pytest.mark.parametrize("words", ["Alt-A O answers it", "Esc leaves it"])
def test_a_review_that_takes_no_plain_key_has_cells_for_its_two(tmp_path, words):
    session, side = _session(tmp_path, "polite")
    trace = tmp_path / "ai.trace"
    with session as s:
        (tmp_path / "ws" / "t2.c").write_text("made in the session\n")
        _start(s, trace, side, True)
        (tmp_path / "ws" / "t3.c").write_text("made by the run\n")
        _end_and_open_the_review(s, trace, side)
        click(s, words, into=4)
        if words.startswith("Alt"):
            assert wait_until(s, lambda: "question armed" in trace.read_text(), 20, what="the review awake"), shown(s)
            assert not any(did in trace.read_text() for did in (KEEP, REVERT))
        else:
            assert wait_until(s, lambda: "[AI] left for later" in shown(s), 20, what="the review left for later"), shown(s)
            assert "question armed" not in trace.read_text()


# @scenario SC-row-keys-09
@needs("git")
def test_the_row_names_the_keys_of_the_question_that_is_open_and_none_after_it(tmp_path):
    """Under "file by file" the row went on naming the review's keys, and after the answer too."""
    r = Review(tmp_path, MANY, SIZES["wide"])
    with r.s as s:
        r.opened()
        assert wait_until(s, lambda: gui_owner.QUESTION_QUIET in r.ws.trace(), 40, what="the review's quiet second")
        assert "f = file by file" in status_row(s), "the long list does not name its keys below:\n" + shown(s)
        click(s, "f = file by file", into=5)
        assert wait_until(s, lambda: "keep many101.txt ?" in shown(s), 20, what="the first file"), shown(s)
        assert "REVERT all" not in status_row(s), "the row names the review's keys at a file's question:\n" + shown(s)
        s.key("\033[5~", delay=0.6)
        assert "y = keep, n = revert" in status_row(s), shown(s)
        click(s, "Esc = later")
        assert wait_until(s, lambda: "file-by-file review done" in shown(s), 20, what="the end of it"), shown(s)
        assert "= later" not in status_row(s), "the row names the keys of a question that is over:\n" + shown(s)
