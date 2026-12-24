"""The row that says a question waits names the key where the key works.

Alt-A O opens the question that waits.  In a text window the row says so.  With the File Manager, a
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
from wpe_driver import OwnWaySession, wait_until

pytestmark = requires("enable-ai")

HERE_ROW = "The assistant asks: Alt-A O to answer"
AWAY_ROW = "The assistant asks: Esc, then Alt-A O"
ESC = "\033"
PLACES = {                      # the keys that put him there
    "File Manager": [ESC + "OR"],
    "window list": [ESC + "w", "l"],
    "Find dialog": [ESC + "s", "f"],
    "command palette": [ESC + "h", "c"],
}
NARROW_COLS = 40
NARROW_ROWS = 24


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
def test_the_words_fit_a_narrow_screen_in_the_short_form(tmp_path):
    s, trace = _waiting_session(tmp_path, cols=NARROW_COLS, rows=NARROW_ROWS)
    with s:
        _start_agent(s, "TASKONE")
        assert wait_until(s, lambda: "question waits for the user" in trace(), 60, what="the review to wait")
        s.key(ESC + "OR", delay=0.9)
        _wait_for_row(s, AWAY_ROW)
        assert len(status_row(s).strip()) <= NARROW_COLS
