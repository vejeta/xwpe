"""A click on the bottom row is the key that stood there when he aimed.

A click on "Alt-A O to open it" opens the review, whose line has "r = REVERT all" under the same pointer: whoever
clicked twice, or once more because the review takes its time, reverted every file.  A row that changed under a
pointer that rests takes no click, however late it comes, until he has clicked somewhere else or typed a key.  A key
that costs something (a, r, y, n) is not taken from the first click on a line that has just come.  Here too the rows of the lines that the debugger, the language server and a copy say.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_row_keys_again.py
"""
import os

import pytest

import gui_owner
from build_config import requires
from host_tools import needs
from test_ai_review_list import FEW, MANY, Review, shown
from test_bar_run_input import QUIT_QUESTION, _bottom, _program_waiting, _text
from test_file_manager_copy import ALT_O, BIG, DEFAULT, _open_files_panel, _open_tree_panel, _op_to, _seed, _typed
from test_lsp_on_the_loop import ALT_Q, SEED as LSP_SEED, _ask, _end_the_stub, _server_env, _started
from test_row_keys import KEEP, PRESS, RELEASE, REVERT, SETTLED, click, place_of
from test_work_filemanager import HELD, _held
from wpe_driver import REVIEW_ROW, WpeSession, release_fifo_hold, wait_trace, wait_until

pytestmark = pytest.mark.wpe_row_budget(150)

DROPPED = "status row click dropped"
REVIEW_LINE = "The review: a = keep all, r = REVERT all, f = file by file, Esc = later"
F8 = "\033[19~"
SHOW_S = 20
ANSWER_LIMIT_S = 2
FILES = 50                        # entries of the folder that is copied


def at_rest(r):
    """The review waits for Alt-A O: the cell of the key's words that the long review's "r = REVERT all" covers."""
    r.ws.ask()
    r.ws.owed()
    r.s._drain(1.5)
    x, y = place_of(r.s, "to open it")
    return x, y


def tap(s, x, y, wait):
    s.key(PRESS % (x, y) + RELEASE % (x, y), delay=wait)


# @scenario SC-row-keys-10
@requires("enable-ai")
@needs("git")
@pytest.mark.parametrize("gap", [0, 0.08, 0.3, 0.8, 1.6, 5])
@pytest.mark.parametrize("reply", [FEW, MANY], ids=["short", "long"])
def test_a_second_click_on_the_key_answers_nothing_and_leaves_the_review_open(tmp_path, reply, gap):
    r = Review(tmp_path, reply, (80, 24))
    with r.s as s:
        x, y = at_rest(r)
        if gap:
            tap(s, x, y, gap)
            tap(s, x, y, 0.8)
        else:
            s.burst(PRESS % (x, y) + RELEASE % (x, y), PRESS % (x, y) + RELEASE % (x, y), delay=0.8)
        assert wait_until(s, lambda: SETTLED in r.ws.trace(), 40, what="the review"), shown(s)
        s._read_for(1.5, 1.5)
        assert REVIEW_ROW not in shown(s).split("\n")[-1], "a double click left the review asleep:\n" + shown(s)
        assert "question opens unarmed" not in r.ws.trace(), r.ws.trace()[-800:]
        tap(s, x + 1, y, 1.6)                   # and a third, impatient, beside it, and a fourth
        tap(s, x, y, 0.8)
        assert not r.answered(), "a repeated click answered the review:\n" + shown(s)
        assert REVIEW_ROW not in shown(s).split("\n")[-1], "the review was left:\n" + shown(s)
        assert (r.ws.dir / "many101.txt").exists()


# @scenario SC-row-keys-11
@requires("enable-ai")
@needs("git")
@pytest.mark.parametrize("how", ["elsewhere", "away and back", "after a key"])
def test_a_click_that_is_meant_counts(tmp_path, how):
    """On another word of the new line; on the same spot after a click somewhere else, or after a key typed."""
    r = Review(tmp_path, MANY, (80, 24))
    with r.s as s:
        x, y = at_rest(r)
        tap(s, x, y, 0.3)
        assert wait_until(s, lambda: gui_owner.QUESTION_QUIET in r.ws.trace(), 40, what="the review"), shown(s)
        assert "r = REVERT all" in shown(s).split("\n")[-1], shown(s)
        does = REVERT
        if how == "elsewhere":
            click(s, "a = keep all", into=2)
            does = KEEP
        else:
            tap(s, x, y, 1.6)
            assert not r.answered(), "the row changed under the pointer and took the click:\n" + shown(s)
            if how == "away and back":
                tap(s, 5, y - 4, 1.6)                      # in the list of the review
            else:
                s.key("z", delay=1.6)
            assert not r.answered() and "r = REVERT all" in shown(s).split("\n")[-1], shown(s)
            tap(s, x, y, 0.5)
        assert wait_until(s, lambda: does in r.ws.trace(), 30, what="the answer"), shown(s)


# @scenario SC-row-keys-16
@requires("enable-ai")
@needs("git")
@pytest.mark.parametrize("words,does", [("r = REVERT", REVERT), ("a = keep", KEEP)])
def test_a_key_that_costs_something_is_not_taken_from_the_first_click_on_a_new_line(tmp_path, words, does):
    """A short review names its keys after one it does not know: a click that comes right behind that key was aimed
    at the bar and answers nothing; one on the line he has read does."""
    ui = tmp_path / "ui1.trace"
    r = Review(tmp_path, FEW, (80, 24))
    with r.s as s:
        r.opened()
        assert wait_until(s, lambda: gui_owner.QUESTION_QUIET in r.ws.trace(), 40, what="the review"), shown(s)
        assert "REVERT" not in s.display()[-1], shown(s)
        x, y = REVIEW_LINE.index(words) + 2, 24           # the line begins in the second column
        s.key("z", delay=0.1)                             # not in one piece with the click: that would be a paste
        tap(s, x + 2, y, 0.6)
        assert place_of(s, words) == (x, y), shown(s)
        assert not r.answered(), "the first click on a line that had just come answered:\n" + shown(s)
        assert DROPPED in ui.read_text(), ui.read_text()[-600:]
        s._read_for(1.5, 1.5)
        tap(s, x + 2, y, 0.5)
        assert wait_until(s, lambda: does in r.ws.trace(), 30, what="the answer"), shown(s)


# @scenario SC-row-keys-12
def test_a_click_on_the_quit_key_the_running_programs_line_names_asks_to_end_the_session(tmp_path):
    with _program_waiting(tmp_path, 80, "his file") as w:
        w.key(F8, delay=0.5)
        assert wait_until(w, lambda: "^F2 Quit" in _bottom(w), SHOW_S, what="the line that refuses the step"), _text(w)
        click(w, "^F2 Quit", into=1)
        assert wait_until(w, lambda: QUIT_QUESTION in _text(w), SHOW_S, what="the question that ends it"), _text(w)


# @scenario SC-row-keys-13
def test_a_click_on_the_language_servers_key_opens_its_menu(tmp_path):
    env = dict(_server_env(tmp_path, ["textDocument/hover"]),
               **gui_owner.product_env("XWPE_DEBUG_ANSWER_TIMEOUT", ANSWER_LIMIT_S))
    with WpeSession(str(tmp_path), LSP_SEED, filename="a.c", env_extra=env, cols=110) as w:
        try:
            assert _started(w, tmp_path), _text(w)
            assert _ask(w, tmp_path, "h", "textDocument/hover"), _text(w)
            assert wait_until(w, lambda: "Alt-Q asks again" in _bottom(w), SHOW_S,
                              what="the line that gives the answer up"), _text(w)
            click(w, "Alt-Q asks again", into=2)
            w.key("?", delay=0.8)
            assert "Alt-Q H" in _text(w), "the click did not begin an Alt-Q:\n" + _text(w)
        finally:
            _end_the_stub(tmp_path)


# @scenario SC-row-keys-14
@pytest.mark.parametrize("where", ["Esc", "Copy"])
def test_a_click_on_the_line_of_a_copy_stops_it(tmp_path, where):
    """A click on "Esc stops it" is the Esc; a click beside it stops nothing."""
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path)
    _seed(wd, DEFAULT, {"src.txt": BIG})
    with WpeSession(wd, "int main;\n", env_extra=env) as s:
        _open_files_panel(s)
        _typed(s, "src.txt")
        _op_to(s, ALT_O, "out.txt")
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        s.key("", delay=0.6)                      # the work is older than its quiet time: it says its line
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        x, y = place_of(s, where)
        tap(s, x + 1, y, 0.2)
        release_fifo_hold(fifo)
        stopped = int(where == "Esc")
        assert wait_trace(s, trace, "work end Copy stopped=%d" % stopped), gui_owner.trace_text(trace)
        assert os.path.exists(os.path.join(wd, "out.txt")) == (not stopped)


# @scenario SC-row-keys-15
def test_a_click_on_the_line_of_a_folder_copy_stops_it(tmp_path):
    wd = str(tmp_path)
    fifo, trace, env = _held(tmp_path)
    _seed(wd, DEFAULT, {"aaa.txt": "a\n"})
    os.makedirs(os.path.join(wd, "many"))
    for i in range(FILES):
        with open(os.path.join(wd, "many", "f%04d.txt" % i), "w") as fh:
            fh.write(BIG)
    with WpeSession(wd, "int main;\n", env_extra=env) as s:
        _open_tree_panel(s)
        _typed(s, "many")
        s.key(ALT_O)
        _typed(s, "out")
        s.key("\r", delay=0.3)
        assert wait_trace(s, trace, HELD), gui_owner.trace_text(trace)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, HELD, count=2), gui_owner.trace_text(trace)
        click(s, "Esc or Ctrl-C stops", into=1)
        release_fifo_hold(fifo)
        assert wait_trace(s, trace, "work end Copy stopped=1"), gui_owner.trace_text(trace)
        assert len(os.listdir(os.path.join(wd, "out"))) < FILES
