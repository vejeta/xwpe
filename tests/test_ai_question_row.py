"""The row that says a review waits names the key where the key works.

Alt-A O opens the review that waits.  In a text window the row says so.  With the File Manager, a
window list, a dialog or the command palette on top, Alt-A is the box's own key, so the row says to leave
first ("Esc, then Alt-A O") and says the same words again, whole, when he is back in his file.  The words
fit at 80 columns and at 40 (the short form).
"""
import pytest

from build_config import requires
from host_tools import needs
from test_ai_changeset import _git_repo
from test_ai_queue import _start_agent
from test_ai_typed_through import AUTO, SEED, WRITE_THEN_DONE, environment, status_row
from wpe_driver import REVIEW_AWAY_ROW, REVIEW_ROW, OwnWaySession, wait_until

pytestmark = requires("enable-ai")

HERE_ROW = REVIEW_ROW + "Alt-A O to open it"
AWAY_ROW = REVIEW_AWAY_ROW + "Esc, then Alt-A O"
ESC = "\033"
PLACES = {                      # the keys that put him there
    "File Manager": [ESC + "OR"],
    "window list": [ESC + "w", "l"],
    "Find dialog": [ESC + "s", "f"],
    "command palette": [ESC + "h", "c"],
}
NARROW_COLS = 40
NARROW_ROWS = 24
RESIZES = [(40, 24), (30, 10), (60, 15), (80, 24)]


def _waiting_session(tmp_path, **kw):
    _git_repo(tmp_path)
    env, trace = environment(tmp_path, WRITE_THEN_DONE, AUTO)
    s = OwnWaySession(str(tmp_path), SEED, env_extra=env, filename="t.c", **kw)
    return s, trace


def _wait_for_row(s, words):
    assert wait_until(s, lambda: words in status_row(s), 10, what="the row %r" % words), status_row(s)


@needs("git")
def test_in_his_file_the_row_names_the_key_and_it_comes_back_after_a_list(tmp_path):
    s, trace = _waiting_session(tmp_path)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        _wait_for_row(s, HERE_ROW)
        for key in PLACES["File Manager"]:
            s.key(key, delay=0.9)
        _wait_for_row(s, AWAY_ROW)
        s.key(ESC, delay=0.9)
        _wait_for_row(s, HERE_ROW)


@needs("git")
@pytest.mark.parametrize("place", ["Find dialog", "command palette"])
def test_in_a_dialog_or_the_palette_the_row_says_to_leave_first(tmp_path, place):
    s, trace = _waiting_session(tmp_path)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        _wait_for_row(s, HERE_ROW)
        for key in PLACES[place]:
            s.key(key, delay=0.9)
        _wait_for_row(s, AWAY_ROW)
        s.key(ESC, delay=0.9)
        _wait_for_row(s, HERE_ROW)


@needs("git")
def test_a_list_that_names_its_own_keys_keeps_the_row_and_the_words_come_back(tmp_path):
    s, trace = _waiting_session(tmp_path)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        _wait_for_row(s, HERE_ROW)
        for key in PLACES["window list"]:
            s.key(key, delay=0.9)
        row = status_row(s)
        assert "Alt-A O" not in row, "the row told a key that is not the list's: %r" % row
        s.key(ESC, delay=0.9)
        _wait_for_row(s, HERE_ROW)


@needs("git")
def test_a_box_that_names_its_keys_has_the_row_and_the_words_come_back(tmp_path):
    s, trace = _waiting_session(tmp_path)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        _wait_for_row(s, HERE_ROW)
        s.key("x", delay=0.5)                      # a changed file: Alt-X asks about saving it
        s.key(ESC + "x", delay=0.9)
        row = status_row(s)
        assert "Alt-A O" not in row and "Esc" in row, "the box's keys are not on the row: %r" % row
        s.key(ESC, delay=0.9)
        _wait_for_row(s, HERE_ROW)


@needs("git")
def test_the_assistants_own_menu_keeps_the_words_of_his_file(tmp_path):
    s, trace = _waiting_session(tmp_path)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        _wait_for_row(s, HERE_ROW)
        s.key(ESC + "a", delay=0.7)                # Alt-A: its menu has the row that opens the question
        row = status_row(s)
        assert HERE_ROW in row, "the menu is no place to leave: %r" % row
        s.key(ESC, delay=0.9)


@needs("git")
def test_under_the_open_review_the_row_never_says_esc(tmp_path):
    """He left the commit's message with Esc and typed on while the review was read again, so it is on the screen and
    waits for its key.  Esc answers it (the changes are kept and r is gone), so the row names Alt-A O and no Esc."""
    s, trace = _waiting_session(tmp_path)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        s.open_question_by_key()
        assert wait_until(s, lambda: "question quiet for a second" in trace(), 60, what="the review")
        s.key("c", delay=0.6)
        assert wait_until(s, lambda: "Commit message" in "\n".join(s.display()), 30, what="the message")
        before = len(trace())
        s.key(ESC, delay=0.0)
        # The Esc has been heard when the pane says so; the changes are read again next.  A letter sent by the clock
        # reaches a busy editor in one piece with the Esc, which is Alt-X, and the message's box stays.
        assert wait_until(s, lambda: "[AI] not committed" in "\n".join(s.display()), 60, what="the Esc, heard")
        s.key("x", delay=0.0)
        # typed while they are read: the review opens asleep; typed as it opens: it falls asleep at the letter
        asleep = ("question opens unarmed", "question became unarmed")
        assert wait_until(s, lambda: any(line in trace()[before:] for line in asleep), 60,
                          what="the review, waiting for its key"), trace()[before:][-2500:]
        _wait_for_row(s, HERE_ROW)
        assert "Esc" not in status_row(s), status_row(s)


@needs("git")
def test_a_resize_leaves_no_letter_of_an_older_row(tmp_path):
    s, trace = _waiting_session(tmp_path)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        _wait_for_row(s, HERE_ROW)
        for cols, rows in RESIZES:
            s.resize(cols, rows)
            s._read_for(0.7, 0.7)
        assert status_row(s).strip() == HERE_ROW, "a letter of an older row stays: %r" % status_row(s)
        s.key(ESC + "OR", delay=0.9)
        s.resize(NARROW_COLS, NARROW_ROWS)
        s._read_for(0.7, 0.7)
        assert status_row(s).strip() == AWAY_ROW, "the words of the wide screen stay: %r" % status_row(s)
        for cols, rows in RESIZES:
            s.resize(cols, rows)
            s._read_for(0.7, 0.7)
        assert status_row(s).strip().startswith(AWAY_ROW), "a letter of an older row stays: %r" % status_row(s)
        s.key(ESC, delay=0.9)
        s.resize(NARROW_COLS, NARROW_ROWS)
        _wait_for_row(s, HERE_ROW)
        assert status_row(s).strip() == HERE_ROW, "a stale letter or a cut row: %r" % status_row(s)
        s.key(ESC + "OR", delay=0.9)
        _wait_for_row(s, AWAY_ROW)
        assert status_row(s).strip() == AWAY_ROW, status_row(s)
        s.key(ESC, delay=0.9)
        _wait_for_row(s, HERE_ROW)
        assert status_row(s).strip() == HERE_ROW, status_row(s)


@needs("git")
def test_the_words_fit_a_narrow_screen_in_the_short_form(tmp_path):
    s, trace = _waiting_session(tmp_path, cols=NARROW_COLS, rows=NARROW_ROWS)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        s.key(ESC + "OR", delay=0.9)
        _wait_for_row(s, AWAY_ROW)
        assert len(status_row(s).strip()) <= NARROW_COLS
